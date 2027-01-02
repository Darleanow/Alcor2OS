/**
 * @file include/alcor2/drivers/console.h
 * @brief Messages of the kernel on the screen, until the terminal of the
 * programs (fb_console.h) takes over, and for the panics.
 */

#ifndef ALCOR2_CONSOLE_H
#define ALCOR2_CONSOLE_H

#include <alcor2/types.h>

/** @brief Colors, 0xRRGGBB. */
typedef struct
{
  u32 foreground;
  u32 background;
} console_theme_t;

/** @param pitch_bytes  Bytes from one row of the screen to the next. */
void console_init(void *fb, u64 width, u64 height, u64 pitch_bytes, u16 bpp);
void console_set_theme(console_theme_t theme);
void console_clear(void);

/** @brief Write a character: Latin-1, or one of \n \r \b \t. */
void console_putchar(char c);
void console_print(const char *s);

/** @brief Write a formatted message, see kvprintf(). */
__attribute__((format(printf, 1, 2))) void console_printf(const char *fmt, ...);

#endif
