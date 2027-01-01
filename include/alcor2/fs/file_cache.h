/**
 * @file include/alcor2/fs/file_cache.h
 * @brief Cached file pages used by demand-paged ELF images.
 */

#ifndef ALCOR2_FILE_CACHE_H
#define ALCOR2_FILE_CACHE_H

#include <alcor2/fs/vfs.h>

/**
 * @brief Return the physical page containing @p file_offset.
 *
 * Pages are cached by mount, inode, and aligned file offset. A cache miss
 * reads a 64 KiB window to preserve sequential-I/O efficiency.
 *
 * @param phys  Receives the physical page address on success.
 * @return 0 on success, or negative errno.
 */
i64 file_cache_get_page(
    const vfs_file_ref_t *file, u64 mount_id, u64 ino, u64 file_offset,
    u64 file_size, u64 *phys
);

/** @brief Invalidate cached pages belonging to one file. */
void file_cache_invalidate(u64 mount_id, u64 ino);

#endif
