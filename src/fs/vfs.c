/**
 * @file src/fs/vfs.c
 * @brief Virtual File System orchestration layer.
 *
 * Implements mount management, the Open File Table (OFT), per-process fd
 * tables, path normalisation, and dispatch to registered filesystem drivers.
 *
 * @par Mount resolution
 * Paths are made absolute with ::vfs_make_absolute - relative paths are
 * anchored to the calling process's CWD stored in @c proc_t::cwd - then
 * normalised in-place by ::vfs_normalize.  ::vfs_find_mount performs
 * longest-prefix matching over the active mount table to select the
 * responsible driver.
 *
 * @par Open File Table lifetime
 * Each ::vfs_oft_entry_t carries a reference count.  ::vfs_oft_retain
 * increments it (fork, dup) and ::vfs_oft_release decrements it; when the
 * count reaches zero the driver's @c close or ::pipe_oft_release is invoked
 * and the slot is returned to the pool.  Per-process fd numbers are small
 * integers that index into this shared table.
 */

#include <alcor2/errno.h>
#include <alcor2/fs/pipe.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/proc/proc.h>

#define VFS_MAX_MOUNTS 16
#define VFS_MAX_OFT    256

/**
 * @brief Internal mount point descriptor.
 *
 * One slot per active mount.  The @c target string is normalised at mount
 * time so that ::vfs_find_mount can compare it directly against normalised
 * absolute paths.
 */
typedef struct
{
  char            target[VFS_PATH_MAX]; /**< Normalised absolute mount point. */
  void           *fs_data; /**< Volume-private data from @c mount callback. */
  const fs_ops_t *ops;     /**< Driver operations for this volume. */
  const fs_type_t *type;   /**< Registered type descriptor. */
  u64              mount_id;
  bool             active; /**< @c true when this slot holds a live mount. */
} vfs_mount_t;

struct vfs_file_ref
{
  i32 oft_idx;
};

static vfs_mount_t                  mounts[VFS_MAX_MOUNTS];
static vfs_oft_entry_t              oft[VFS_MAX_OFT];
static u64                          next_mount_id = 1;
static vfs_file_cache_invalidate_fn file_cache_invalidator;

static const fs_type_t             *fs_registry[8];
static u32                          fs_registry_count = 0;

/** @brief Return @c true if @p path begins with @p prefix as a path component.
 */
static bool vfs_path_starts_with(const char *path, const char *prefix)
{
  if(prefix[0] == '/' && prefix[1] == '\0')
    return path[0] == '/';

  u64 plen = kstrlen(prefix);
  if(kstrncmp(path, prefix, plen) == 0)
    return path[plen] == '\0' || path[plen] == '/';
  return false;
}

/**
 * @brief Find the mount whose target is the longest prefix of @p path.
 *
 * Sets @p *rel_path to the portion of @p path after the mount target; it is
 * set to @c "/" when the path exactly equals the mount point.
 *
 * @param path      Normalised absolute path to look up.
 * @param rel_path  Out-pointer receiving the driver-relative path; may be @c
 * NULL.
 * @return Pointer to the best-matching mount, or @c NULL if none is active.
 */
static vfs_mount_t *vfs_find_mount(const char *path, const char **rel_path)
{
  vfs_mount_t *best     = NULL;
  u64          best_len = 0;

  for(u32 i = 0; i < VFS_MAX_MOUNTS; i++) {
    if(!mounts[i].active)
      continue;
    u64 plen = kstrlen(mounts[i].target);
    if(vfs_path_starts_with(path, mounts[i].target) && plen >= best_len) {
      best     = &mounts[i];
      best_len = plen;
    }
  }

  if(best && rel_path) {
    if(best_len == 1)
      *rel_path = path;
    else
      *rel_path = path + best_len;
    if((*rel_path)[0] == '\0')
      *rel_path = "/";
  }
  return best;
}

/**
 * @brief Normalise an absolute path in-place.
 *
 * Collapses repeated slashes, resolves @c . components, and resolves @c ..
 * by stripping the preceding segment.  The root @c / is always preserved.
 *
 * @param path  Buffer of at least ::VFS_PATH_MAX bytes containing an
 *              absolute path.  Modified in-place.
 */
static void vfs_normalize(char *path)
{
  if(!path || path[0] != '/')
    return;

  char  res[VFS_PATH_MAX];
  char *out = res;
  *out++    = '/';

  const char *curr = path + 1;
  while(*curr) {
    while(*curr == '/')
      curr++;
    if(!*curr)
      break;

    const char *start = curr;
    while(*curr && *curr != '/')
      curr++;
    u64 len = (u64)(curr - start);

    if(len == 1 && start[0] == '.')
      continue;
    if(len == 2 && start[0] == '.' && start[1] == '.') {
      if(out > res + 1) {
        while(out > res + 1 && *(out - 1) != '/')
          out--;
        if(out > res + 1 && *(out - 1) == '/')
          out--;
      }
      continue;
    }

    if(out > res + 1)
      *out++ = '/';
    kmemcpy(out, start, len);
    out += len;
  }
  *out = '\0';
  kstrncpy(path, res, VFS_PATH_MAX);
}

/**
 * @brief Build an absolute, normalised path in @p out.
 *
 * If @p path is relative it is appended to the calling process's CWD,
 * falling back to @c "/" when no process is running.  The result is always
 * normalised via ::vfs_normalize.
 *
 * @param path  Input path (absolute or relative).
 * @param out   Destination buffer of at least ::VFS_PATH_MAX bytes.
 * @return @c false if the path is too long.
 */
static bool vfs_make_absolute(const char *path, char *out)
{
  u64 total = kstrlen(path);
  if(path[0] == '/') {
    kstrncpy(out, path, VFS_PATH_MAX);
  } else {
    proc_t     *p   = proc_leader(proc_current());
    const char *cwd = (p && p->cwd[0]) ? p->cwd : "/";
    kstrncpy(out, cwd, VFS_PATH_MAX);
    u64 len = kstrlen(out);
    if(out[len - 1] != '/') {
      out[len++] = '/';
      out[len]   = '\0';
    }
    total = kstrlcat(out, path, VFS_PATH_MAX);
  }
  vfs_normalize(out);
  return total < VFS_PATH_MAX;
}

/**
 * @brief Find the mount that holds @p path.
 *
 * @param path   Input path (absolute or relative).
 * @param abs    Buffer of ::VFS_PATH_MAX bytes that @p rel points into.
 * @param mount  Receives the mount.
 * @param rel    Receives the path inside the mount.
 * @return 0, @c -ENAMETOOLONG or @c -ENOENT.
 */
static i64 vfs_locate(
    const char *path, char *abs, vfs_mount_t **mount, const char **rel
)
{
  if(!vfs_make_absolute(path, abs))
    return -ENAMETOOLONG;
  *mount = vfs_find_mount(abs, rel);
  return *mount ? 0 : -ENOENT;
}

/** @brief Allocate and zero a free OFT slot; refcount is initialised to 1. */
static i32 oft_alloc(void)
{
  for(i32 i = 0; i < VFS_MAX_OFT; i++) {
    if(!oft[i].in_use) {
      kzero(&oft[i], sizeof(vfs_oft_entry_t));
      oft[i].in_use   = true;
      oft[i].refcount = 1;
      return i;
    }
  }
  return -ENFILE;
}

/**
 * @brief Translate a process fd number to its OFT index.
 *
 * @return OFT index on success, or @c -1 if @p fd is out of range, closed,
 *         or the OFT slot is no longer in use.
 */
static i32 fd_to_oft(i64 fd)
{
  proc_t *p = proc_leader(proc_current());
  if(!p || fd < 0 || fd >= VFS_MAX_FD)
    return -1;
  i32 idx = p->fds[fd];
  if(idx < 0 || idx >= VFS_MAX_OFT || !oft[idx].in_use)
    return -1;
  return idx;
}

void vfs_oft_retain(i32 idx)
{
  if(idx >= 0 && idx < VFS_MAX_OFT && oft[idx].in_use)
    oft[idx].refcount++;
}

void vfs_oft_release(i32 idx)
{
  if(idx < 0 || idx >= VFS_MAX_OFT || !oft[idx].in_use)
    return;

  if(--oft[idx].refcount > 0)
    return;

  if(oft[idx].pipe) {
    if(oft[idx].kind == VFS_KIND_PIPE_RD)
      pipe_rd_release(oft[idx].pipe);
    else
      pipe_wr_release(oft[idx].pipe);
  }

  if(oft[idx].handle && oft[idx].ops && oft[idx].ops->close)
    oft[idx].ops->close(oft[idx].handle);

  oft[idx].in_use = false;
}

/** @brief Put an open file in the first free descriptor from @p min on. */
static i64 install_fd_from(i32 oft_idx, i64 min)
{
  proc_t *p = proc_leader(proc_current());
  for(i64 fd = min; fd < VFS_MAX_FD; fd++) {
    if(p->fds[fd] < 0) {
      p->fds[fd]        = oft_idx;
      p->fd_cloexec[fd] = 0;
      return fd;
    }
  }
  return -EMFILE;
}

i64 vfs_install_fd(i32 oft_idx)
{
  return install_fd_from(oft_idx, 0);
}

void vfs_init(void)
{
  kzero(mounts, sizeof(mounts));
  kzero(oft, sizeof(oft));
  next_mount_id          = 1;
  file_cache_invalidator = NULL;
}

i64 vfs_register_fs(const fs_type_t *fstype)
{
  if(fs_registry_count >= 8)
    return -ENOMEM;
  for(u32 i = 0; i < fs_registry_count; i++) {
    if(kstreq(fs_registry[i]->name, fstype->name))
      return -EEXIST;
  }
  fs_registry[fs_registry_count++] = fstype;
  return 0;
}

i64 vfs_mount(const char *source, const char *target, const char *fstype)
{
  const fs_type_t *type = NULL;
  for(u32 i = 0; i < fs_registry_count; i++) {
    if(kstreq(fs_registry[i]->name, fstype)) {
      type = fs_registry[i];
      break;
    }
  }
  if(!type)
    return -ENODEV;

  i32 slot = -1;
  for(i32 i = 0; i < VFS_MAX_MOUNTS; i++) {
    if(!mounts[i].active) {
      slot = i;
      break;
    }
  }
  if(slot < 0)
    return -ENOMEM;

  void *fs_data = type->mount(source, 0);
  if(!fs_data)
    return -EINVAL;

  mounts[slot].active   = true;
  mounts[slot].type     = type;
  mounts[slot].ops      = type->ops;
  mounts[slot].fs_data  = fs_data;
  mounts[slot].mount_id = next_mount_id++;
  if(next_mount_id == 0)
    next_mount_id = 1;
  kstrncpy(mounts[slot].target, target, VFS_PATH_MAX);
  vfs_normalize(mounts[slot].target);

  return 0;
}

static bool can_read(u32 flags)
{
  return (flags & O_ACCMODE) != O_WRONLY;
}

static bool can_write(u32 flags)
{
  return (flags & O_ACCMODE) != O_RDONLY;
}

static i64 create_file(
    const vfs_mount_t *mount, const char *rel, u32 flags, vfs_stat_t *st
)
{
  if(!mount->ops->create)
    return -EROFS;
  i64 ret = mount->ops->create(mount->fs_data, rel);
  if(ret < 0 && (ret != -EEXIST || (flags & O_EXCL)))
    return ret;
  return mount->ops->stat(mount->fs_data, rel, st);
}

/** @brief Whether a file that exists can be opened with @p flags. */
static i64 check_open(const fs_ops_t *ops, u8 type, u32 flags)
{
  if((flags & O_CREAT) && (flags & O_EXCL))
    return -EEXIST;
  if((flags & O_DIRECTORY) && type != VFS_DIRECTORY)
    return -ENOTDIR;
  if(type == VFS_DIRECTORY && (can_write(flags) || (flags & O_CREAT)))
    return -EISDIR;
  return can_write(flags) && !ops->create ? -EROFS : 0;
}

/** @brief Give a descriptor to a file that the driver opened. */
static i64 install_file(
    const vfs_mount_t *mount, fs_handle_t fh, const vfs_stat_t *st, u32 flags
)
{
  i32 idx = oft_alloc();
  if(idx < 0) {
    mount->ops->close(fh);
    return idx;
  }
  oft[idx].handle   = fh;
  oft[idx].ops      = mount->ops;
  oft[idx].flags    = flags & ~(O_CREAT | O_EXCL | O_TRUNC | O_CLOEXEC);
  oft[idx].mount_id = mount->mount_id;
  oft[idx].st_dev   = st->dev;
  oft[idx].ino      = st->ino;

  i64 fd = vfs_install_fd(idx);
  if(fd < 0)
    vfs_oft_release(idx);
  else if(flags & O_CLOEXEC)
    proc_leader(proc_current())->fd_cloexec[fd] = 1;
  return fd;
}

i64 vfs_open(const char *path, u32 flags)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;

  vfs_stat_t st;
  ret = mount->ops->stat(mount->fs_data, rel, &st);
  if(ret == -ENOENT && (flags & O_CREAT))
    ret = create_file(mount, rel, flags, &st);
  else if(ret == 0)
    ret = check_open(mount->ops, st.type, flags);
  if(ret < 0)
    return ret;

  fs_handle_t fh = mount->ops->open(mount->fs_data, rel, O_RDONLY);
  if(!fh)
    return -ENFILE;
  if((flags & O_TRUNC) && can_write(flags) && st.type == VFS_FILE) {
    ret = mount->ops->truncate(fh, 0);
    if(file_cache_invalidator)
      file_cache_invalidator(mount->mount_id, st.ino);
    if(ret < 0) {
      mount->ops->close(fh);
      return ret;
    }
  }
  return install_file(mount, fh, &st, flags);
}

i64 vfs_read(i64 fd, void *buf, u64 count)
{
  i32 oft_idx = fd_to_oft(fd);
  if(oft_idx < 0)
    return -EBADF;

  vfs_oft_entry_t *e = &oft[oft_idx];
  if(e->kind == VFS_KIND_PIPE_RD)
    return pipe_read_obj(e->pipe, buf, count);
  if(!can_read(e->flags))
    return -EBADF;

  i64 bytes = e->ops->read(e->handle, buf, count, e->offset);
  if(bytes > 0)
    e->offset += (u64)bytes;
  return bytes;
}

static i64
    write_file(vfs_oft_entry_t *e, const void *buf, u64 count, u64 offset)
{
  i64 bytes = e->ops->write(e->handle, buf, count, offset);
  if(bytes > 0 && file_cache_invalidator)
    file_cache_invalidator(e->mount_id, e->ino);
  return bytes;
}

i64 vfs_write(i64 fd, const void *buf, u64 count)
{
  i32 oft_idx = fd_to_oft(fd);
  if(oft_idx < 0)
    return -EBADF;

  vfs_oft_entry_t *e = &oft[oft_idx];
  if(e->kind == VFS_KIND_PIPE_WR)
    return pipe_write_obj(e->pipe, buf, count);
  if(!can_write(e->flags))
    return -EBADF;

  if(e->flags & O_APPEND) {
    vfs_stat_t st;
    if(e->ops->fstat(e->handle, &st) == 0)
      e->offset = st.size;
  }

  i64 bytes = write_file(e, buf, count, e->offset);
  if(bytes > 0)
    e->offset += (u64)bytes;
  return bytes;
}

/** @brief Get the file of @p fd for an access at @p offset. */
static i64 seekable_file(i64 fd, i64 offset, vfs_oft_entry_t **entry)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(oft[idx].kind != VFS_KIND_FILE)
    return -ESPIPE;
  *entry = &oft[idx];
  return offset < 0 ? -EINVAL : 0;
}

i64 vfs_pread(i64 fd, void *buf, u64 count, i64 offset)
{
  vfs_oft_entry_t *e;
  i64              ret = seekable_file(fd, offset, &e);
  if(ret == 0 && !can_read(e->flags))
    ret = -EBADF;
  return ret < 0 ? ret : e->ops->read(e->handle, buf, count, (u64)offset);
}

i64 vfs_pwrite(i64 fd, const void *buf, u64 count, i64 offset)
{
  vfs_oft_entry_t *e;
  i64              ret = seekable_file(fd, offset, &e);
  if(ret == 0 && !can_write(e->flags))
    ret = -EBADF;
  return ret < 0 ? ret : write_file(e, buf, count, (u64)offset);
}

i64 vfs_close(i64 fd)
{
  proc_t *p = proc_leader(proc_current());
  if(!p || fd < 0 || fd >= VFS_MAX_FD)
    return -EBADF;
  i32 oft_idx = p->fds[fd];
  if(oft_idx < 0)
    return -EBADF;

  vfs_oft_release(oft_idx);
  p->fds[fd]        = -1;
  p->fd_cloexec[fd] = 0;
  return 0;
}

i64 vfs_stat(const char *path, vfs_stat_t *st)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;
  return mount->ops->stat(mount->fs_data, rel, st);
}

i64 vfs_fstat(i64 fd, vfs_stat_t *st)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(oft[idx].pipe) {
    kzero(st, sizeof(*st));
    st->type = VFS_FIFO;
    return 0;
  }
  return oft[idx].ops->fstat(oft[idx].handle, st);
}

static vfs_oft_entry_t *vfs_file_ref_entry(const vfs_file_ref_t *ref)
{
  if(!ref || ref->oft_idx < 0 || ref->oft_idx >= VFS_MAX_OFT ||
     !oft[ref->oft_idx].in_use || oft[ref->oft_idx].kind != VFS_KIND_FILE)
    return NULL;
  return &oft[ref->oft_idx];
}

vfs_file_ref_t *vfs_file_ref_create(i64 fd)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0 || oft[idx].kind != VFS_KIND_FILE)
    return NULL;

  vfs_file_ref_t *ref = (vfs_file_ref_t *)kmalloc(sizeof(*ref));
  if(!ref)
    return NULL;
  ref->oft_idx = idx;
  vfs_oft_retain(idx);
  return ref;
}

void vfs_file_ref_release(vfs_file_ref_t *ref)
{
  if(!ref)
    return;
  vfs_oft_release(ref->oft_idx);
  kfree(ref);
}

i64 vfs_file_ref_read_at(
    const vfs_file_ref_t *ref, void *buf, u64 count, u64 offset
)
{
  vfs_oft_entry_t *entry = vfs_file_ref_entry(ref);
  if(!entry)
    return -EBADF;
  if(!entry->ops->read)
    return -ENOSYS;
  return entry->ops->read(entry->handle, buf, count, offset);
}

i64 vfs_file_ref_stat(const vfs_file_ref_t *ref, vfs_stat_t *st)
{
  if(!st)
    return -EINVAL;
  vfs_oft_entry_t *entry = vfs_file_ref_entry(ref);
  if(!entry)
    return -EBADF;
  if(!entry->ops->fstat)
    return -ENOSYS;
  return entry->ops->fstat(entry->handle, st);
}

u64 vfs_file_ref_mount_id(const vfs_file_ref_t *ref)
{
  vfs_oft_entry_t *entry = vfs_file_ref_entry(ref);
  return entry ? entry->mount_id : 0;
}

void vfs_set_file_cache_invalidator(vfs_file_cache_invalidate_fn invalidate)
{
  file_cache_invalidator = invalidate;
}

i64 vfs_mkdir(const char *path)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;
  return mount->ops->mkdir ? mount->ops->mkdir(mount->fs_data, rel) : -EROFS;
}

i64 vfs_unlink(const char *path)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;
  return mount->ops->unlink ? mount->ops->unlink(mount->fs_data, rel) : -EROFS;
}

i64 vfs_rmdir(const char *path)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;
  return mount->ops->rmdir ? mount->ops->rmdir(mount->fs_data, rel) : -EROFS;
}

i64 vfs_seek(i64 fd, i64 offset, i32 whence)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  vfs_oft_entry_t *e = &oft[idx];

  if(e->pipe)
    return -ESPIPE;

  u64 base;
  switch(whence) {
  case SEEK_SET:
    base = 0;
    break;
  case SEEK_CUR:
    base = e->offset;
    break;
  case SEEK_END: {
    vfs_stat_t st;
    if(e->ops->fstat(e->handle, &st) < 0)
      return -EINVAL;
    base = st.size;
    break;
  }
  default:
    return -EINVAL;
  }

  i64 target = (i64)base + offset;
  if(target < 0)
    return -EINVAL;
  e->offset = (u64)target;
  return target;
}

i64 vfs_getdents(i64 fd, void *buf, u64 count)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;

  if(!oft[idx].ops || !oft[idx].ops->readdir)
    return -ENOTDIR;

  vfs_oft_entry_t *e       = &oft[idx];
  u8              *out     = (u8 *)buf;
  u64              written = 0;

  for(;;) {
    vfs_stat_t st;
    char       name[VFS_NAME_MAX + 1];
    i64        ret = e->ops->readdir(e->handle, e->offset, name, &st);
    if(ret <= 0) {
      if(written == 0 && ret < 0)
        return ret;
      break;
    }

    u32 namelen = (u32)kstrlen(name);
    u32 reclen  = (u32)((19 + namelen + 1 + 7) & ~7ULL);

    if(written + reclen > count) {
      if(written == 0)
        return -EINVAL;
      break;
    }

    dirent_t *d = (dirent_t *)(out + written);
    d->d_ino    = st.ino;
    d->d_off    = (i64)(e->offset + 1);
    d->d_reclen = (u16)reclen;
    d->d_type   = st.type == VFS_DIRECTORY ? DT_DIR
                  : st.type == VFS_CHARDEV ? DT_CHR
                                           : DT_REG;
    kstrncpy(d->d_name, name, namelen + 1);

    written += reclen;
    e->offset++;
  }

  return (i64)written;
}

i64 vfs_chdir(const char *path)
{
  char abs[VFS_PATH_MAX];
  if(!vfs_make_absolute(path, abs))
    return -ENAMETOOLONG;
  vfs_stat_t st;
  i64        ret = vfs_stat(abs, &st);
  if(ret < 0)
    return ret;
  if(st.type != VFS_DIRECTORY)
    return -ENOTDIR;
  proc_t *p = proc_leader(proc_current());
  if(p)
    kstrncpy(p->cwd, abs, VFS_PATH_MAX);
  return 0;
}

const char *vfs_getcwd(void)
{
  proc_t *p = proc_leader(proc_current());
  return p ? p->cwd : "/";
}

#define RENAME_CHUNK 4096

/**
 * @brief Rename (move) a file, copying across mount points if necessary.
 *
 * Opens @p oldpath and @p newpath directly through their driver handles to
 * avoid consuming process fd slots.  The copy-and-unlink is not atomic.
 * Directories and files larger than 16 MiB are rejected.
 */
i64 vfs_rename(const char *oldpath, const char *newpath)
{
  char abs_old[VFS_PATH_MAX];
  char abs_new[VFS_PATH_MAX];
  vfs_make_absolute(oldpath, abs_old);
  vfs_make_absolute(newpath, abs_new);

  vfs_stat_t st;
  if(vfs_stat(abs_old, &st) < 0)
    return -ENOENT;
  if(st.type == VFS_DIRECTORY)
    return -EISDIR;
  if(st.size > 16ULL * 1024 * 1024)
    return -ENOSYS;

  const char  *src_rel, *dst_rel;
  vfs_mount_t *src_m = vfs_find_mount(abs_old, &src_rel);
  vfs_mount_t *dst_m = vfs_find_mount(abs_new, &dst_rel);
  if(!src_m || !dst_m)
    return -ENOENT;

  fs_handle_t src_fh = src_m->ops->open(src_m->fs_data, src_rel, O_RDONLY);
  if(!src_fh)
    return -ENOENT;

  fs_handle_t dst_fh =
      dst_m->ops->open(dst_m->fs_data, dst_rel, O_WRONLY | O_CREAT | O_TRUNC);
  if(!dst_fh) {
    src_m->ops->close(src_fh);
    return -EIO;
  }
  vfs_stat_t dst_st;
  bool       have_dst_stat =
      dst_m->ops->fstat && dst_m->ops->fstat(dst_fh, &dst_st) == 0;
  if(have_dst_stat && file_cache_invalidator)
    file_cache_invalidator(dst_m->mount_id, dst_st.ino);

  u8 *rename_buf = kmalloc(RENAME_CHUNK);
  if(!rename_buf) {
    src_m->ops->close(src_fh);
    dst_m->ops->close(dst_fh);
    return -ENOMEM;
  }

  u64 off = 0;
  i64 n;
  while((n = src_m->ops->read(src_fh, rename_buf, RENAME_CHUNK, off)) > 0) {
    dst_m->ops->write(dst_fh, rename_buf, (u64)n, off);
    off += (u64)n;
  }

  kfree(rename_buf);

  src_m->ops->close(src_fh);
  dst_m->ops->close(dst_fh);
  if(have_dst_stat && file_cache_invalidator)
    file_cache_invalidator(dst_m->mount_id, dst_st.ino);
  src_m->ops->unlink(src_m->fs_data, src_rel);
  return 0;
}

i64 vfs_readlink(const char *path, char *buf, u64 cap)
{
  char         abs[VFS_PATH_MAX];
  const char  *rel;
  vfs_mount_t *mount;
  i64          ret = vfs_locate(path, abs, &mount, &rel);
  if(ret < 0)
    return ret;
  return mount->ops->readlink
             ? mount->ops->readlink(mount->fs_data, rel, buf, cap)
             : -EINVAL;
}

i64 vfs_ftruncate(i64 fd, u64 length)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(!oft[idx].ops || !oft[idx].ops->truncate || !can_write(oft[idx].flags))
    return -EINVAL;
  i64 rc = oft[idx].ops->truncate(oft[idx].handle, length);
  if(rc == 0 && file_cache_invalidator)
    file_cache_invalidator(oft[idx].mount_id, oft[idx].ino);
  return rc;
}

i64 vfs_ioctl(i64 fd, u64 request, u64 arg)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(oft[idx].pipe)
    return -ENOTTY;
  if(!oft[idx].ops || !oft[idx].ops->ioctl)
    return -ENOTTY;
  return oft[idx].ops->ioctl(oft[idx].handle, request, arg);
}

i64 vfs_get_flags(i64 fd)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  return oft[idx].flags;
}

i64 vfs_set_flags(i64 fd, u32 flags)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  const u32 changeable = O_APPEND | O_NONBLOCK;
  oft[idx].flags       = (oft[idx].flags & ~changeable) | (flags & changeable);
  return 0;
}

i64 vfs_dup(i64 oldfd, i64 min)
{
  i32 idx = fd_to_oft(oldfd);
  if(idx < 0)
    return -EBADF;
  if(min < 0 || min >= VFS_MAX_FD)
    return -EINVAL;
  i64 newfd = install_fd_from(idx, min);
  if(newfd >= 0)
    vfs_oft_retain(idx);
  return newfd;
}

i64 vfs_dup2(i64 oldfd, i64 newfd)
{
  i32 idx = fd_to_oft(oldfd);
  if(idx < 0 || newfd < 0 || newfd >= VFS_MAX_FD)
    return -EBADF;
  if(oldfd == newfd)
    return newfd;
  proc_t *p = proc_leader(proc_current());
  if(p->fds[newfd] >= 0)
    vfs_close(newfd);
  p->fds[newfd]        = idx;
  p->fd_cloexec[newfd] = 0;
  vfs_oft_retain(idx);
  return newfd;
}

i32 vfs_select_read_ready(i64 fd)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(oft[idx].kind == VFS_KIND_PIPE_WR)
    return -EBADF;
  if(oft[idx].kind == VFS_KIND_PIPE_RD)
    return pipe_poll_read_ready(oft[idx].pipe) ? 1 : 0;
  if(oft[idx].ops && oft[idx].ops->poll)
    return (oft[idx].ops->poll(oft[idx].handle, POLL_IN) & POLL_IN) ? 1 : 0;
  return 1;
}

i32 vfs_select_write_ready(i64 fd)
{
  i32 idx = fd_to_oft(fd);
  if(idx < 0)
    return -EBADF;
  if(oft[idx].kind == VFS_KIND_PIPE_RD)
    return -EBADF;
  if(oft[idx].kind == VFS_KIND_PIPE_WR)
    return pipe_poll_write_ready(oft[idx].pipe) ? 1 : 0;
  if(oft[idx].ops && oft[idx].ops->poll)
    return (oft[idx].ops->poll(oft[idx].handle, POLL_OUT) & POLL_OUT) ? 1 : 0;
  return 1;
}

bool vfs_fd_is_valid(i64 fd)
{
  return fd_to_oft(fd) >= 0;
}

i32 vfs_oft_alloc_pipe(i32 kind, void *pipe)
{
  i32 idx = oft_alloc();
  if(idx < 0)
    return idx;
  oft[idx].kind  = kind;
  oft[idx].pipe  = pipe;
  oft[idx].flags = kind == VFS_KIND_PIPE_WR ? O_WRONLY : O_RDONLY;
  return idx;
}

void vfs_proc_init_fds(i32 *fds)
{
  for(int i = 0; i < VFS_MAX_FD; i++)
    fds[i] = -1;
}

void vfs_proc_inherit_fds(
    i32 *child_fds, u8 *child_clox, const i32 *parent_fds, const u8 *parent_clox
)
{
  for(int i = 0; i < VFS_MAX_FD; i++) {
    child_fds[i]  = parent_fds[i];
    child_clox[i] = parent_clox[i];
    if(child_fds[i] >= 0)
      vfs_oft_retain(child_fds[i]);
  }
}

void vfs_proc_release_fds(i32 *fds)
{
  for(int i = 0; i < VFS_MAX_FD; i++) {
    if(fds[i] >= 0) {
      vfs_oft_release(fds[i]);
      fds[i] = -1;
    }
  }
}

void vfs_proc_close_cloexec_fds(void)
{
  proc_t *p = proc_leader(proc_current());
  for(int i = 0; i < VFS_MAX_FD; i++) {
    if(p->fd_cloexec[i] && p->fds[i] >= 0) {
      vfs_oft_release(p->fds[i]);
      p->fds[i]        = -1;
      p->fd_cloexec[i] = 0;
    }
  }
}
