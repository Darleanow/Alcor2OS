/**
 * @file src/kernel/drivers/fb_console/grid.c
 * @brief Content of the terminal: the cells, and the history above them.
 *
 * Both are in one ring of rows. To scroll, the first row of the screen becomes
 * the last one of the history: nothing is copied. Pixels are for render.c.
 */

#include <alcor2/drivers/fb_console.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

static fb_cell_t blank_cell(void)
{
  return (fb_cell_t) {.cp = ' ', .fg = fb_ctx.cur_fg, .bg = fb_ctx.cur_bg};
}

bool grid_resize(int cols, int rows)
{
  size_t     shown_cells = (size_t)rows * (size_t)cols;
  size_t     ring_cells  = shown_cells + (size_t)HISTORY_ROWS * (size_t)cols;
  fb_cell_t *cells       = kmalloc(ring_cells * sizeof(fb_cell_t));
  fb_cell_t *shown       = kmalloc(shown_cells * sizeof(fb_cell_t));
  if(!cells || !shown) {
    kfree(cells);
    kfree(shown);
    return false;
  }
  for(size_t i = 0; i < ring_cells; i++)
    cells[i] = blank_cell();

  kfree(fb_ctx.cells);
  kfree(fb_ctx.shown);
  fb_ctx.cells    = cells;
  fb_ctx.shown    = shown;
  fb_ctx.cols     = cols;
  fb_ctx.rows     = rows;
  fb_ctx.top      = 0;
  fb_ctx.history  = 0;
  fb_ctx.view     = 0;
  fb_ctx.cx       = 0;
  fb_ctx.cy       = 0;
  fb_ctx.saved_cx = 0;
  fb_ctx.saved_cy = 0;

  fb_ctx.scroll_top = 0;
  fb_ctx.scroll_bot = rows - 1;
  return true;
}

void erase_rect(int y0, int x0, int y1, int x1)
{
  y0 = y0 < 0 ? 0 : y0;
  x0 = x0 < 0 ? 0 : x0;
  y1 = y1 >= fb_ctx.rows ? fb_ctx.rows - 1 : y1;
  x1 = x1 >= fb_ctx.cols ? fb_ctx.cols - 1 : x1;
  for(int y = y0; y <= y1; y++)
    for(int x = x0; x <= x1; x++)
      *cell_at(x, y) = blank_cell();
}

void move_rows(int top, int bot, int n)
{
  int height = bot - top + 1;
  int shift  = n < 0 ? -n : n;
  if(top < 0 || bot >= fb_ctx.rows || height <= 0 || shift == 0)
    return;
  if(shift > height)
    shift = height;

  for(int i = 0; i < height - shift; i++) {
    /* Start from the side that is overwritten last. */
    int row = n > 0 ? bot - i : top + i;
    kmemcpy(
        cell_at(0, row), cell_at(0, n > 0 ? row - shift : row + shift),
        (size_t)fb_ctx.cols * sizeof(fb_cell_t)
    );
  }
  if(n > 0)
    erase_rect(top, 0, top + shift - 1, fb_ctx.cols - 1);
  else
    erase_rect(bot - shift + 1, 0, bot, fb_ctx.cols - 1);
}

void line_feed(void)
{
  if(fb_ctx.cy != fb_ctx.scroll_bot) {
    if(fb_ctx.cy < fb_ctx.rows - 1)
      fb_ctx.cy++;
  } else if(fb_ctx.scroll_top == 0 && fb_ctx.scroll_bot == fb_ctx.rows - 1) {
    fb_ctx.top = (fb_ctx.top + 1) % (HISTORY_ROWS + fb_ctx.rows);
    if(fb_ctx.history < HISTORY_ROWS)
      fb_ctx.history++;
    erase_rect(fb_ctx.cy, 0, fb_ctx.cy, fb_ctx.cols - 1);
  } else {
    move_rows(fb_ctx.scroll_top, fb_ctx.scroll_bot, -1);
  }
}

/* Wrapping waits for the next character: a line that fills the screen width
 * exactly is not followed by an empty one. */
void put_cp_at_cursor(u32 cp)
{
  if(fb_ctx.cx >= fb_ctx.cols) {
    fb_ctx.cx = 0;
    line_feed();
  }
  *cell_at(fb_ctx.cx, fb_ctx.cy) = (fb_cell_t) {
      .cp   = cp,
      .fg   = fb_ctx.cur_fg,
      .bg   = fb_ctx.cur_bg,
      .attr = fb_ctx.cur_attr,
  };
  fb_ctx.last_cp = cp;
  fb_ctx.cx++;
}

/** @brief Rows to scroll at the next tick, towards the history if positive. */
static int scroll_request;

void       fb_console_scrollback_up(int lines)
{
  scroll_request += lines;
}

void fb_console_scrollback_down(int lines)
{
  scroll_request -= lines;
}

bool apply_scroll_request(void)
{
  int view       = fb_ctx.view + scroll_request;
  scroll_request = 0;
  if(view > fb_ctx.history)
    view = fb_ctx.history;
  if(view < 0)
    view = 0;
  bool changed = view != fb_ctx.view;
  fb_ctx.view  = view;
  return changed;
}
