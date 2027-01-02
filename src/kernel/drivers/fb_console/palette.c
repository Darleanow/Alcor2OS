/**
 * @file src/kernel/drivers/fb_console/palette.c
 * @brief Catppuccin Mocha ANSI palette and xterm-256 resolution.
 *
 * Indices 0..15 of the 256-colour palette are the 16-colour tables.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

const u32 ansi16_fg[8] = {
    0x45475au, 0xf38ba8u, 0xa6e3a1u, 0xf9e2afu,
    0x89b4fau, 0xf5c2e7u, 0x94e2d5u, 0xbac2deu,
};

const u32 ansi16_fg_bright[8] = {
    0x585b70u, 0xf38ba8u, 0xa6e3a1u, 0xf9e2afu,
    0x89b4fau, 0xcba6f7u, 0x89dcebu, 0xa6adc8u,
};

/** @brief Level of one axis (0 to 5) of the cube: 0, 95, 135, 175, 215, 255. */
static u32 cube_level(u32 axis)
{
  return axis ? 55 + 40 * axis : 0;
}

/* 0-15: the ANSI colours, 16-231: a 6x6x6 cube, 232-255: greys. */
u32 ansi256_to_rgb(unsigned idx)
{
  if(idx < 8)
    return ansi16_fg[idx];
  if(idx < 16)
    return ansi16_fg_bright[idx - 8];
  if(idx < 232) {
    idx -= 16;
    return cube_level(idx / 36) << 16 | cube_level(idx / 6 % 6) << 8 |
           cube_level(idx % 6);
  }
  return (8 + 10 * (idx - 232)) * 0x010101u;
}
