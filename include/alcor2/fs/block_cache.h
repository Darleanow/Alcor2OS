/**
 * @file include/alcor2/fs/block_cache.h
 * @brief Disk blocks kept in memory, with delayed writes.
 *
 * Reads fetch the next blocks of a sequential access in advance. Writes stay in
 * memory and reach the disk in groups, at most ::BLOCK_CACHE_DELAY_MS later.
 */

#ifndef ALCOR2_FS_BLOCK_CACHE_H
#define ALCOR2_FS_BLOCK_CACHE_H

#include <alcor2/fs/blockdev.h>
#include <alcor2/types.h>

/** @brief Longest time a write stays in memory only. */
#define BLOCK_CACHE_DELAY_MS 500

/**
 * @brief Put the cache in front of a disk. There is a single one.
 *
 * @param device  Device to cache, must stay valid.
 * @return The device to use instead.
 */
const blockdev_t *block_cache_init(const blockdev_t *device);

/** @brief Write everything to the disk. @return 0 or negative errno. */
i64 block_cache_flush(void);

#endif
