/**
 * @file include/alcor2/sys/user.h
 * @brief Checked access to the memory of the calling process.
 *
 * A page that is not mapped yet (stack, demand-paged ELF, fork) is loaded by
 * the check, so what it accepts can be dereferenced until the end of the
 * syscall.
 */

#ifndef ALCOR2_SYS_USER_H
#define ALCOR2_SYS_USER_H

#include <alcor2/types.h>

/** @brief Whether @p size bytes at @p ptr can be read. */
bool user_range_ok(u64 ptr, u64 size);

/** @brief Whether @p size bytes at @p ptr can be read and written. */
bool user_range_writable(u64 ptr, u64 size);

/** @brief Whether @p ptr is a string of less than 4096 bytes. */
bool user_string_ok(u64 ptr);

/** @return 0, or @c -EFAULT if the destination is not accessible. */
i64 copy_to_user(u64 dst, const void *src, u64 size);

/** @return 0, or @c -EFAULT if the source is not accessible. */
i64 copy_from_user(void *dst, u64 src, u64 size);

#endif
