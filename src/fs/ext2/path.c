/**
 * @file src/fs/ext2/path.c
 * @brief Path resolution, symlink following, and the @ref ext2_stat /
 *        @ref ext2_readlink endpoints.
 *
 * Walks a path component-by-component, following symlinks with a recursion
 * depth cap to bound runaway loops. Symlink-target reading covers both fast
 * symlinks (target inline in @c i_block[]) and slow symlinks (target stored in
 * the first data block).
 */

#include <alcor2/errno.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <fs/ext2/internal.h>

/**
 * @brief Inline-storage capacity for fast symlinks.
 *
 * ext2 stores the @c i_block[] array as 15 x @c u32; targets up to 60
 * bytes fit inline and skip the data-block round trip.
 */
#define EXT2_FAST_SYMLINK_MAX 60u

/**
 * @brief Read the target of a symlink inode into a buffer.
 *
 * Handles both fast symlinks (target <= @ref EXT2_FAST_SYMLINK_MAX bytes,
 * stored inline in @c i_block[]) and slow symlinks (target stored in the
 * first data block).
 *
 * @param vol    Volume.
 * @param inode  Symlink inode.
 * @param buf    Output buffer.
 * @param bufsz  Buffer size.
 * @return 0 on success, negative errno on error.
 */
static i64 read_symlink_target(
    const ext2_volume_t *vol, const ext2_inode_t *inode, char *buf, u32 bufsz
)
{
  u32 len = inode->i_size;
  if(len == 0 || len >= bufsz)
    return -EINVAL;

  if(len <= EXT2_FAST_SYMLINK_MAX) {
    kmemcpy(buf, (const u8 *)inode->i_block, len);
  } else {
    u8 *blk = cache_get_block(vol->block_size);
    if(!blk)
      return -ENOMEM;
    if(vol_read_block(vol, inode->i_block[0], blk) < 0) {
      cache_put_block(blk);
      return -EIO;
    }
    kmemcpy(buf, blk, len);
    cache_put_block(blk);
  }
  buf[len] = '\0';
  return 0;
}

/** @brief Links followed in one path before it counts as a loop. */
#define SYMLINK_MAX_FOLLOW 8

/** @brief State of a path walk, too large for the kernel stack. */
typedef struct
{
  char rest[VFS_PATH_MAX];      /**< Part of the path left to walk. */
  char target[VFS_PATH_MAX];    /**< Target of the last link, then the rest. */
  char name[EXT2_NAME_MAX + 1]; /**< Current component. */
} path_walk_t;

/** @brief Copy the next component of @p *p to @p name and skip it.
 * @return Its length, 0 at the end, or -ENAMETOOLONG. */
static i64 next_component(const char **p, char *name)
{
  while(**p == '/')
    (*p)++;
  u32 len = 0;
  for(; **p && **p != '/'; (*p)++) {
    if(len == EXT2_NAME_MAX)
      return -ENAMETOOLONG;
    name[len++] = **p;
  }
  name[len] = '\0';
  while(**p == '/')
    (*p)++;
  return len;
}

/**
 * @brief Walk @p path from the root of the volume.
 *
 * A link replaces the walked part of the path with its target, and the walk
 * goes on from the directory that holds the link.
 *
 * @param follow_last  Whether a link at the end of the path is followed.
 */
static i64 walk_path(
    const ext2_volume_t *vol, const char *path, bool follow_last,
    path_walk_t *walk, u32 *ino, ext2_inode_t *inode
)
{
  if(kstrlen(path) >= VFS_PATH_MAX)
    return -ENAMETOOLONG;
  kstrncpy(walk->rest, path, VFS_PATH_MAX);

  const char *p     = walk->rest;
  int         links = 0;
  *ino              = EXT2_ROOT_INODE;
  i64 ret           = read_inode(vol, *ino, inode);
  while(ret == 0) {
    i64 len = next_component(&p, walk->name);
    if(len <= 0)
      return len;
    if((inode->i_mode & EXT2_S_IFMT) != EXT2_S_IFDIR)
      return -ENOTDIR;

    u32          next_ino;
    u8           type;
    ext2_inode_t next;
    ret = dir_find_entry(vol, inode, walk->name, &next_ino, &type);
    if(ret == 0)
      ret = read_inode(vol, next_ino, &next);
    if(ret < 0)
      return ret;

    if((next.i_mode & EXT2_S_IFMT) != EXT2_S_IFLNK || (!follow_last && !*p)) {
      *ino   = next_ino;
      *inode = next;
      continue;
    }

    if(++links > SYMLINK_MAX_FOLLOW)
      return -ELOOP;
    ret = read_symlink_target(vol, &next, walk->target, VFS_PATH_MAX);
    if(ret < 0)
      return ret;
    if(kstrlen(walk->target) + 1 + kstrlen(p) >= VFS_PATH_MAX)
      return -ENAMETOOLONG;
    kstrlcat(walk->target, "/", VFS_PATH_MAX);
    kstrlcat(walk->target, p, VFS_PATH_MAX);
    kstrncpy(walk->rest, walk->target, VFS_PATH_MAX);
    p = walk->rest;
    if(*p == '/') {
      *ino = EXT2_ROOT_INODE;
      ret  = read_inode(vol, *ino, inode);
    }
  }
  return ret;
}

static i64 resolve(
    const ext2_volume_t *vol, const char *path, bool follow_last, u32 *out_ino,
    ext2_inode_t *out_inode
)
{
  path_walk_t *walk = kmalloc(sizeof(*walk));
  if(!walk)
    return -ENOMEM;
  i64 ret = walk_path(vol, path, follow_last, walk, out_ino, out_inode);
  kfree(walk);
  return ret;
}

i64 resolve_path(
    const ext2_volume_t *vol, const char *path, u32 *out_ino,
    ext2_inode_t *out_inode
)
{
  return resolve(vol, path, true, out_ino, out_inode);
}

i64 resolve_link(
    const ext2_volume_t *vol, const char *path, u32 *out_ino,
    ext2_inode_t *out_inode
)
{
  return resolve(vol, path, false, out_ino, out_inode);
}

void path_split(const char *path, char *parent, char *name)
{
  u32 len        = kstrlen(path);
  i32 last_slash = -1;

  for(u32 i = 0; i < len; i++) {
    if(path[i] == '/')
      last_slash = (i32)i;
  }

  if(last_slash <= 0) {
    parent[0] = '/';
    parent[1] = '\0';
    if(path[0] == '/')
      kstrncpy(name, path + 1, EXT2_NAME_MAX + 1);
    else
      kstrncpy(name, path, EXT2_NAME_MAX + 1);
  } else {
    kmemcpy(parent, path, (u64)last_slash);
    parent[last_slash] = '\0';
    kstrncpy(name, path + last_slash + 1, EXT2_NAME_MAX + 1);
  }
}

/**
 * @brief Translate an ext2 on-disk mode field to a directory-entry
 *        file_type code.
 *
 * @c i_mode encodes the kind of inode in its high bits; @c file_type is the
 * user-facing summary stat reports.
 *
 * @param mode  Raw @c i_mode value.
 * @return Matching @c EXT2_FT_* code (or @c EXT2_FT_UNKNOWN).
 */
static u8 mode_to_file_type(u16 mode)
{
  switch(mode & EXT2_S_IFMT) {
  case EXT2_S_IFREG:
    return EXT2_FT_REG_FILE;
  case EXT2_S_IFDIR:
    return EXT2_FT_DIR;
  case EXT2_S_IFLNK:
    return EXT2_FT_SYMLINK;
  case EXT2_S_IFCHR:
    return EXT2_FT_CHRDEV;
  case EXT2_S_IFBLK:
    return EXT2_FT_BLKDEV;
  case EXT2_S_IFIFO:
    return EXT2_FT_FIFO;
  case EXT2_S_IFSOCK:
    return EXT2_FT_SOCK;
  default:
    return EXT2_FT_UNKNOWN;
  }
}

i64 ext2_stat(const ext2_volume_t *vol, const char *path, ext2_entry_t *entry)
{
  if(!vol || !vol->mounted || !path || !entry)
    return -EINVAL;

  u32          ino;
  ext2_inode_t inode;
  i64          ret = resolve_path(vol, path, &ino, &inode);
  if(ret < 0)
    return ret;

  const char *slash = kstrrchr(path, '/');
  kstrncpy(entry->name, slash ? slash + 1 : path, sizeof(entry->name));
  entry->inode     = ino;
  entry->size      = inode.i_size;
  entry->file_type = mode_to_file_type(inode.i_mode);
  return 0;
}

i64 ext2_readlink(
    const ext2_volume_t *vol, const char *path, char *buf, u64 cap
)
{
  if(!vol || !vol->mounted || !path || !buf || cap == 0)
    return -EINVAL;

  u32          ino;
  ext2_inode_t inode;
  i64          ret = resolve_link(vol, path, &ino, &inode);
  if(ret < 0)
    return ret;
  if((inode.i_mode & EXT2_S_IFMT) != EXT2_S_IFLNK)
    return -EINVAL;

  char target[VFS_PATH_MAX];
  ret = read_symlink_target(vol, &inode, target, sizeof(target));
  if(ret < 0)
    return ret;
  if(inode.i_size >= cap)
    return -ENAMETOOLONG;
  kmemcpy(buf, target, inode.i_size);
  return inode.i_size;
}
