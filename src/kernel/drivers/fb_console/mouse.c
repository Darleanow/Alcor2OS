/**
 * @file src/kernel/drivers/fb_console/mouse.c
 * @brief Arrow of the mouse: white, with a black border to be visible on any
 * background. Where it was, the cells are drawn again.
 */

#include <alcor2/drivers/mouse.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief One row per entry, the most significant bit on the left. */
static const u16 cursor_bitmap[19] = {
    0x8000, /* 1............... */
    0xC000, /* 11.............. */
    0xE000, /* 111............. */
    0xF000, /* 1111............ */
    0xF800, /* 11111........... */
    0xFC00, /* 111111.......... */
    0xFE00, /* 1111111......... */
    0xFF00, /* 11111111........ */
    0xFF80, /* 111111111....... */
    0xFFC0, /* 1111111111...... */
    0xFFE0, /* 11111111111..... */
    0xFE00, /* 1111111......... */
    0xEE00, /* 111.111......... */
    0xCE00, /* 11..111......... */
    0x8700, /* 1....111........ */
    0x0700, /* .....111........ */
    0x0380, /* ......111....... */
    0x0380, /* ......111....... */
    0x0100, /* .......1........ */
};

#define MOUSE_CURSOR_W    12
#define MOUSE_CURSOR_H    19

#define MOUSE_CURSOR_FILL 0xFFFFFFu
#define MOUSE_CURSOR_HALO 0x000000u
#define BIT_MSB_16        0x8000u

/** @brief Where the arrow is on the screen. */
static struct
{
  bool drawn;
  i32  x;
  i32  y;
} arrow;

/** @brief Whether the arrow has this pixel. It has none outside of its rows
 * and columns. */
static inline bool cursor_bit(int row, int col)
{
  if(row < 0 || row >= MOUSE_CURSOR_H || col < 0 || col >= MOUSE_CURSOR_W)
    return false;
  return (cursor_bitmap[row] & (BIT_MSB_16 >> col)) != 0;
}

/* First a halo on the unset pixels that touch a set one, then the body. */
void arrow_draw(void)
{
  i32 cx = arrow.x;
  i32 cy = arrow.y;
  for(int row = -1; row <= MOUSE_CURSOR_H; row++) {
    for(int col = -1; col <= MOUSE_CURSOR_W; col++) {
      if(cursor_bit(row, col))
        continue;
      bool border = false;
      for(int dy = -1; dy <= 1 && !border; dy++)
        for(int dx = -1; dx <= 1 && !border; dx++)
          if((dx || dy) && cursor_bit(row + dy, col + dx))
            border = true;
      if(border)
        fb_put_pixel((u32)(cx + col), (u32)(cy + row), MOUSE_CURSOR_HALO);
    }
  }
  for(int row = 0; row < MOUSE_CURSOR_H; row++) {
    for(int col = 0; col < MOUSE_CURSOR_W; col++) {
      if(cursor_bit(row, col))
        fb_put_pixel((u32)(cx + col), (u32)(cy + row), MOUSE_CURSOR_FILL);
    }
  }
}

/** @brief Cell column or row of a pixel, or one outside of the grid. */
static int cell_of(i32 pixel, int cell_size)
{
  return pixel < fb_ctx.margin ? -1 : (pixel - fb_ctx.margin) / cell_size;
}

/* The fill is for the margins, which belong to no cell. */
static void arrow_erase(void)
{
  i32 x1 = arrow.x + MOUSE_CURSOR_W;
  i32 y1 = arrow.y + MOUSE_CURSOR_H;
  for(i32 y = arrow.y - 1; y <= y1; y++)
    for(i32 x = arrow.x - 1; x <= x1; x++)
      fb_put_pixel((u32)x, (u32)y, fb_ctx.default_bg);
  forget_cells(
      cell_of(arrow.x - 1, fb_ctx.cell_w), cell_of(arrow.y - 1, fb_ctx.cell_h),
      cell_of(x1, fb_ctx.cell_w), cell_of(y1, fb_ctx.cell_h)
  );
  arrow.drawn = false;
}

bool arrow_moved(void)
{
  if(!mouse_has_moved())
    return false;
  i32 x, y;
  mouse_get_cursor(&x, &y);
  return !arrow.drawn || x != arrow.x || y != arrow.y;
}

bool arrow_begin(void)
{
  if(!arrow_moved())
    return false;
  if(arrow.drawn)
    arrow_erase();
  mouse_get_cursor(&arrow.x, &arrow.y);
  arrow.drawn = true;
  return true;
}

bool arrow_covers(int col, int row)
{
  return arrow.drawn && col >= cell_of(arrow.x - 1, fb_ctx.cell_w) &&
         col <= cell_of(arrow.x + MOUSE_CURSOR_W, fb_ctx.cell_w) &&
         row >= cell_of(arrow.y - 1, fb_ctx.cell_h) &&
         row <= cell_of(arrow.y + MOUSE_CURSOR_H, fb_ctx.cell_h);
}

void arrow_forget(void)
{
  arrow.drawn = false;
}
