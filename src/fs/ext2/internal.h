/**
 * @file src/fs/ext2/internal.h
 * @brief Shared state, sizing macros, and private helpers for the ext2
 *        module split.
 *
 * Only for the source files under @c src/fs/ext2/. The public API is in @c
 * <alcor2/fs/ext2.h>.
 */

#ifndef ALCOR2_FS_EXT2_INTERNAL_H
#define ALCOR2_FS_EXT2_INTERNAL_H

#include <alcor2/fs/blockdev.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/types.h>

/** @brief Maximum mounted ext2 volumes. */
#define EXT2_MAX_VOLUMES 4

/** @brief Maximum open files, all volumes included. */
#define EXT2_MAX_FILES 256

/** @brief Scratch blocks in the pool, enough for nested indirect reads. */
#define EXT2_BLOCK_CACHE_SIZE 8

/** @brief Largest block size held by the scratch pool. */
#define EXT2_MAX_BLOCK_SIZE 4096

/** @brief Most contiguous blocks read by one disk command (64 KiB). */
#define EXT2_READ_RUN_MAX 16

/** @brief Mounted volumes. */
extern ext2_volume_t g_volumes[EXT2_MAX_VOLUMES];

/** @brief Block device mounted when no source is given. */
extern const blockdev_t *g_default_dev;

/** @brief Open files. */
extern ext2_file_t g_files[EXT2_MAX_FILES];

/**
 * @brief Borrow a scratch buffer, from the pool if it fits.
 *
 * @param size  Required buffer size in bytes.
 * @return Pointer to a usable buffer (pool or heap), or @c NULL on OOM.
 */
u8 *cache_get_block(u32 size);

/**
 * @brief Release a buffer previously returned by @ref cache_get_block.
 *
 * @param buf  Buffer to release.
 */
void cache_put_block(u8 *buf);

/**
 * @brief Read a sector run from a volume.
 *
 * Adds the partition LBA so callers stay in partition-local sector coordinates.
 *
 * @param vol     Source volume.
 * @param sector  Sector offset within the partition.
 * @param count   Sector count.
 * @param buf     Destination buffer.
 * @return Bytes read on success, negative errno on I/O failure.
 */
static inline i64
    vol_read_sectors(const ext2_volume_t *vol, u32 sector, u32 count, void *buf)
{
  return vol->dev->read(vol->dev->ctx, vol->partition_lba + sector, count, buf);
}

/**
 * @brief Companion of @ref vol_read_sectors for writes.
 *
 * @param vol     Target volume.
 * @param sector  Sector offset within the partition.
 * @param count   Sector count.
 * @param buf     Source buffer.
 * @return Bytes written on success, negative errno on I/O failure.
 */
static inline i64 vol_write_sectors(
    const ext2_volume_t *vol, u32 sector, u32 count, const void *buf
)
{
  return vol->dev->write(
      vol->dev->ctx, vol->partition_lba + sector, count, buf
  );
}

/**
 * @brief Read one filesystem block (vol-relative) into @p buf.
 *
 * @param vol    Source volume.
 * @param block  Block number (0 = superblock area).
 * @param buf    Destination buffer of @c vol->block_size bytes.
 * @return 0 on success, negative errno on I/O failure.
 */
i64 vol_read_block(const ext2_volume_t *vol, u32 block, void *buf);

/**
 * @brief Companion of @ref vol_read_block for writes.
 *
 * @param vol    Target volume.
 * @param block  Block number.
 * @param buf    Source buffer of @c vol->block_size bytes.
 * @return 0 on success, negative errno on I/O failure.
 */
i64 vol_write_block(const ext2_volume_t *vol, u32 block, const void *buf);

/**
 * @brief Flush the in-memory superblock + group descriptor table back to disk.
 *
 * @param vol  Volume to flush.
 * @return 0 on success, negative errno on I/O failure.
 */
i64 flush_metadata(ext2_volume_t *vol);

/** @brief Driver record given to the VFS by @ref ext2_init. */
extern const fs_type_t g_ext2_fstype;

/**
 * @brief Resolve a file-block index into its on-disk block number.
 *
 * @param vol         Source volume.
 * @param inode       File inode (read-only - no allocation happens here).
 * @param file_block  Zero-based file block index.
 * @return On-disk block number, or 0 when the index is unallocated.
 */
u32 get_block_num(
    const ext2_volume_t *vol, const ext2_inode_t *inode, u32 file_block
);

/**
 * @brief Ensure a block is allocated for file-block index @p file_block.
 *
 * Allocates the data block, plus any indirect blocks along the way, then
 * patches them into @p inode 's block array.
 *
 * @param vol              Target volume.
 * @param inode            File inode; mutated in place when new blocks are
 *                         added.
 * @param file_block       Zero-based file block index.
 * @param preferred_group  Group hint passed through to @ref alloc_block -
 *                         pass the inode's group to keep allocations local.
 * @return On-disk block number, or 0 on allocation failure.
 */
u32 alloc_file_block(
    ext2_volume_t *vol, ext2_inode_t *inode, u32 file_block, u32 preferred_group
);

/**
 * @brief Free the blocks of @p inode from @p first_block of the file onwards.
 *
 * The caller writes the inode.
 */
void free_blocks_from(ext2_volume_t *vol, ext2_inode_t *inode, u32 first_block);

/** @brief Free every block of @p inode. The caller writes the inode. */
static inline void free_inode_blocks(ext2_volume_t *vol, ext2_inode_t *inode)
{
  free_blocks_from(vol, inode, 0);
}

/** @brief Whether the entry at @p off of a directory block is well formed. */
bool dirent_valid(const u8 *block, u32 block_size, u32 off);

/**
 * @brief Resolve a full path to an inode number + inode struct.
 *
 * Symlinks are followed, the last one included.
 *
 * @param vol         Source volume.
 * @param path        Absolute path.
 * @param out_ino     Out: resolved inode number.
 * @param out_inode   Out: resolved inode struct.
 * @return 0 on success, @c -ENOENT when any component is missing.
 */
i64 resolve_path(
    const ext2_volume_t *vol, const char *path, u32 *out_ino,
    ext2_inode_t *out_inode
);

/**
 * @brief Like @ref resolve_path, but a link at the end of the path is the
 *        result instead of what it points to.
 */
i64 resolve_link(
    const ext2_volume_t *vol, const char *path, u32 *out_ino,
    ext2_inode_t *out_inode
);

/**
 * @brief Drop one link from a non-directory inode, freeing it if unused.
 *
 * The caller flushes the metadata.
 */
void drop_inode_link(ext2_volume_t *vol, u32 ino, ext2_inode_t *inode);

/**
 * @brief Split a path into its parent and final component.
 *
 * @param path    Input path.
 * @param parent  Out: parent path (or @c "/" when at root).
 * @param name    Out: final component, truncated to @c EXT2_NAME_MAX.
 */
void path_split(const char *path, char *parent, char *name);

/**
 * @brief Look up an entry by @p name inside directory @p dir_inode.
 *
 * @param vol        Source volume.
 * @param dir_inode  Directory inode to search.
 * @param name       Entry name (NUL-terminated).
 * @param out_ino    Out: matching inode number.
 * @param out_type   Out: directory entry's @c file_type byte.
 * @return 0 on hit, @c -ENOENT on miss, @c -EIO on read failure.
 */
i64 dir_find_entry(
    const ext2_volume_t *vol, const ext2_inode_t *dir_inode, const char *name,
    u32 *out_ino, u8 *out_type
);

/**
 * @brief Insert a new entry into @p dir_inode (creating a new data block if
 *        no existing block has room).
 *
 * @param vol        Target volume.
 * @param dir_ino    Directory inode number (needed to persist size growth).
 * @param dir_inode  Directory inode; mutated in place.
 * @param name       Entry name.
 * @param inode_num  Inode number to point at.
 * @param file_type  @c EXT2_FT_* byte for the new entry.
 * @return 0 on success, negative errno on OOM / I/O failure.
 */
i64 dir_add_entry(
    ext2_volume_t *vol, u32 dir_ino, ext2_inode_t *dir_inode, const char *name,
    u32 inode_num, u8 file_type
);

/**
 * @brief Remove the entry named @p name from @p dir_inode.
 *
 * Merges the deleted entry's @c rec_len into its predecessor when one exists,
 * else clears its @c inode to mark it free.
 *
 * @param vol        Target volume.
 * @param dir_inode  Directory inode.
 * @param name       Entry name to drop.
 * @return 0 on hit, @c -ENOENT on miss, @c -EIO on I/O failure.
 */
i64 dir_remove_entry(
    const ext2_volume_t *vol, const ext2_inode_t *dir_inode, const char *name
);

/**
 * @brief Check whether @p dir_inode contains anything beyond @c . and @c ..
 *
 * @return true when empty (or unreadable - fail safe), false when it holds
 *         user entries.
 */
bool dir_is_empty(const ext2_volume_t *vol, const ext2_inode_t *dir_inode);

/**
 * @brief Read inode @p ino from disk into @p inode.
 *
 * @param vol    Source volume.
 * @param ino    1-based inode number.
 * @param inode  Destination inode struct.
 * @return 0 on success, negative errno on invalid @p ino or I/O failure.
 */
i64 read_inode(const ext2_volume_t *vol, u32 ino, ext2_inode_t *inode);

/**
 * @brief Allocate one block on @p vol, biased toward @p preferred_group.
 *
 * The other groups are tried in order when it is full.
 *
 * @param vol              Target volume.
 * @param preferred_group  Group to consult first.
 * @return Block number on success, 0 when every group is full.
 */
u32 alloc_block(ext2_volume_t *vol, u32 preferred_group);

/**
 * @brief Mark @p block free on @p vol.
 *
 * @param vol    Source volume.
 * @param block  Block number to free.
 * @return 0 on success, negative errno on out-of-range / I/O failure.
 */
i64 free_block(ext2_volume_t *vol, u32 block);

/**
 * @brief Allocate one inode on @p vol, biased toward @p preferred_group.
 *
 * @param vol              Target volume.
 * @param preferred_group  Group to consult first.
 * @param is_dir           When true, also bumps @c bg_used_dirs_count.
 * @return Inode number on success, 0 when every group is full.
 */
u32 alloc_inode(ext2_volume_t *vol, u32 preferred_group, bool is_dir);

/**
 * @brief Mark inode @p ino free on @p vol.
 *
 * @param vol     Source volume.
 * @param ino     1-based inode number.
 * @param is_dir  When true, decrements @c bg_used_dirs_count.
 * @return 0 on success, negative errno on out-of-range / I/O failure.
 */
i64 free_inode(ext2_volume_t *vol, u32 ino, bool is_dir);

/**
 * @brief Persist @p inode for inode number @p ino back to disk.
 *
 * @param vol    Target volume.
 * @param ino    1-based inode number.
 * @param inode  Inode struct to persist.
 * @return 0 on success, negative errno on invalid @p ino or I/O failure.
 */
i64 write_inode(const ext2_volume_t *vol, u32 ino, const ext2_inode_t *inode);

#endif /* ALCOR2_FS_EXT2_INTERNAL_H */
