/**
 * @file include/alcor2/tty.h
 * @brief Input side of the terminal: key bytes, line editing and Ctrl-C.
 */

#ifndef ALCOR2_TTY_H
#define ALCOR2_TTY_H

#include <alcor2/types.h>

void tty_init(void);

/** @brief Queue one input byte. Called from the keyboard interrupt. */
void tty_input(u8 byte);

/**
 * @brief read(2) on the terminal.
 * @return Bytes read, 0 at the end of the input, or negative errno.
 */
i64 tty_read(char *buf, u64 count);

/** @brief Whether @ref tty_read would return at once. */
bool tty_readable(void);

/** @brief Settings and foreground group. @return -ENOTTY for the others. */
i64 tty_ioctl(u64 request, u64 arg);

#endif
