/**
 * @file src/drivers/console/console.c
 * @brief Messages of the boot and of the panics, on the screen and in the log.
 *
 * No colours and no escape sequences: the terminal of the programs is in
 * src/kernel/drivers/fb_console.
 */

#include "font.h"
#include <alcor2/drivers/console.h>
#include <alcor2/drivers/klog.h>
#include <alcor2/drivers/pixel.h>
#include <alcor2/kstdlib.h>
#include <alcor2/types.h>
#include <stdarg.h>

#define FONT_W    8
#define FONT_H    16
#define TAB_WIDTH (4 * FONT_W)

static struct
{
  volatile u8 *base;
  u64          width;
  u64          height;
  u64          pitch;
  u8           bytes_pp;
  u32          fg;
  u32          bg;
  u32          x; /* of the next character, in pixels */
  u32          y;
} ctx;

static void put_pixel(u32 x, u32 y, u32 color)
{
  if(x < ctx.width && y < ctx.height)
    pixel_write(
        ctx.base + y * ctx.pitch + (u64)x * ctx.bytes_pp, ctx.bytes_pp, color
    );
}

static void clear_rows(u64 first, u64 end)
{
  for(u64 y = first; y < end; y++)
    for(u64 x = 0; x < ctx.width; x++)
      put_pixel((u32)x, (u32)y, ctx.bg);
}

void console_init(void *fb, u64 width, u64 height, u64 pitch_bytes, u16 bpp)
{
  ctx.base     = fb;
  ctx.width    = width;
  ctx.height   = height;
  ctx.pitch    = pitch_bytes;
  ctx.bytes_pp = pixel_bytes(bpp);
  ctx.fg       = 0xFFFFFF;
  ctx.bg       = 0x000000;
  ctx.x        = 0;
  ctx.y        = 0;
}

void console_set_theme(console_theme_t theme)
{
  ctx.fg = theme.foreground;
  ctx.bg = theme.background;
}

void console_clear(void)
{
  clear_rows(0, ctx.height);
  ctx.x = 0;
  ctx.y = 0;
}

static void draw_glyph(char c)
{
  const u8 *glyph = font_latin1[(u8)c];
  for(u32 row = 0; row < FONT_H; row++)
    for(u32 col = 0; col < FONT_W; col++) {
      bool ink = (glyph[row] & (0x80u >> col)) != 0;
      put_pixel(ctx.x + col, ctx.y + row, ink ? ctx.fg : ctx.bg);
    }
}

static void scroll(void)
{
  u64 kept = ctx.height - FONT_H;
  for(u64 y = 0; y < kept; y++) {
    volatile u8 *row = ctx.base + y * ctx.pitch;
    kmemcpy(
        (void *)row, (const void *)(row + FONT_H * ctx.pitch),
        ctx.width * ctx.bytes_pp
    );
  }
  clear_rows(kept, ctx.height);
}

void console_putchar(char c)
{
  klog_putc(c);
  switch(c) {
  case '\n':
    ctx.x = 0;
    ctx.y += FONT_H;
    break;
  case '\r':
    ctx.x = 0;
    break;
  case '\t':
    ctx.x = (ctx.x + TAB_WIDTH) & ~(TAB_WIDTH - 1u);
    break;
  case '\b':
    if(ctx.x >= FONT_W) {
      ctx.x -= FONT_W;
      draw_glyph(' ');
    }
    break;
  default:
    draw_glyph(c);
    ctx.x += FONT_W;
    break;
  }

  if(ctx.x + FONT_W > ctx.width) {
    ctx.x = 0;
    ctx.y += FONT_H;
  }
  if(ctx.y + FONT_H > ctx.height) {
    scroll();
    ctx.y -= FONT_H;
  }
}

void console_print(const char *s)
{
  while(*s)
    console_putchar(*s++);
}

void console_printf(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  kvprintf(console_putchar, fmt, args);
  va_end(args);
}
