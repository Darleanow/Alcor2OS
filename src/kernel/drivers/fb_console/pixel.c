/**
 * @file src/kernel/drivers/fb_console/pixel.c
 * @brief Raw framebuffer pixel primitives for the fb_console module.
 *
 * Every higher layer (cell, flush, mouse cursor) goes through these.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

u8 bytes_pp_from_bpp(u16 bpp)
{
  switch(bpp) {
  case 24:
    return 3;
  case 16:
    return 2;
  default:
    return 4;
  }
}

void fb_put_pixel(u32 x, u32 y, u32 color)
{
  if(!fb_ctx.base || x >= fb_ctx.width || y >= fb_ctx.height)
    return;
  volatile u8 *p =
      fb_ctx.base + (u64)y * fb_ctx.pitch + (u64)x * fb_ctx.bytes_pp;
  switch(fb_ctx.bytes_pp) {
  case 4:
    *(volatile u32 *)p = color | BGRA_OPAQUE_ALPHA;
    return;
  case 3:
    p[0] = (u8)color;
    p[1] = (u8)(color >> 8);
    p[2] = (u8)(color >> 16);
    return;
  case 2: /* RGB565 */
    *(volatile u16 *)p =
        (u16)(((color >> 8) & 0xF800u) | ((color >> 5) & 0x07E0u) |
              ((color >> 3) & 0x001Fu));
    return;
  default:
    return;
  }
}

void clear_framebuffer(void)
{
  for(u32 y = 0; y < fb_ctx.height; y++) {
    if(fb_ctx.bytes_pp == 4)
      fill32(
          (volatile u32 *)(fb_ctx.base + (u64)y * fb_ctx.pitch),
          BGRA_OPAQUE_ALPHA | fb_ctx.default_bg, (u32)fb_ctx.width
      );
    else
      for(u32 x = 0; x < fb_ctx.width; x++)
        fb_put_pixel(x, y, fb_ctx.default_bg);
  }
}
