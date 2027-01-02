/**
 * @file include/alcor2/drivers/pixel.h
 * @brief Pixels of a framebuffer, in the formats that we support.
 */

#ifndef ALCOR2_DRIVERS_PIXEL_H
#define ALCOR2_DRIVERS_PIXEL_H

#include <alcor2/types.h>

/** @brief Size of a pixel. Unknown depths count as 32 bits. */
static inline u8 pixel_bytes(u16 bpp)
{
  return bpp == 24 ? 3 : bpp == 16 ? 2 : 4;
}

/** @brief Write the color 0xRRGGBB in a pixel of @p bytes bytes. */
static inline void pixel_write(volatile u8 *pixel, u8 bytes, u32 color)
{
  if(bytes == 4) {
    *(volatile u32 *)pixel = 0xFF000000u | color;
  } else if(bytes == 3) {
    pixel[0] = (u8)color;
    pixel[1] = (u8)(color >> 8);
    pixel[2] = (u8)(color >> 16);
  } else { /* RGB565 */
    *(volatile u16 *)pixel =
        (u16)(((color >> 8) & 0xF800u) | ((color >> 5) & 0x07E0u) |
              ((color >> 3) & 0x001Fu));
  }
}

#endif
