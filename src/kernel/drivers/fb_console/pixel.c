/**
 * @file src/kernel/drivers/fb_console/pixel.c
 * @brief Pixels of the framebuffer, at any depth.
 */

#include <alcor2/drivers/pixel.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

void fb_put_pixel(u32 x, u32 y, u32 color)
{
  if(!fb_ctx.base || x >= fb_ctx.width || y >= fb_ctx.height)
    return;
  u64 offset = (u64)y * fb_ctx.pitch + (u64)x * fb_ctx.bytes_pp;
  pixel_write(fb_ctx.base + offset, fb_ctx.bytes_pp, color);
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
