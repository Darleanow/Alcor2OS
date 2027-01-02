/**
 * @file src/kernel/drivers/fb_console/flush.c
 * @brief Character emission and repaint of the cells that changed.
 *
 * @ref put_cp_at_cursor writes one codepoint in the grid, @ref flush_batch
 * turns the dirty cells into pixels at the end of the write.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

void flush_batch(void)
{
  if(!fb_ctx.cells)
    return;
  int r0 = fb_ctx.batch_r0 < 0 ? 0 : fb_ctx.batch_r0;
  int r1 = fb_ctx.batch_r1 >= fb_ctx.rows ? fb_ctx.rows - 1 : fb_ctx.batch_r1;
  for(int row = r0; row <= r1; row++)
    for(int col = 0; col < fb_ctx.cols; col++) {
      fb_cell_t *cell = cell_at(col, row);
      if(cell->dirty) {
        cell->dirty = 0;
        blit_cell(col, row);
      }
    }
}

void line_feed(void)
{
  if(fb_ctx.cy != fb_ctx.scroll_bot) {
    if(fb_ctx.cy < fb_ctx.rows - 1)
      fb_ctx.cy++;
  } else if(fb_ctx.scroll_top == 0 && fb_ctx.scroll_bot == fb_ctx.rows - 1) {
    scroll_one();
  } else {
    move_rows(fb_ctx.scroll_top, fb_ctx.scroll_bot, -1);
  }
}

/**
 * @brief Write @p cp in @p c with the current colours and attributes.
 *
 * Identical content is skipped: editors often repaint unchanged lines.
 */
static void commit_cell_at(fb_cell_t *c, u32 cp)
{
  if(c->cp == cp && c->fg == fb_ctx.cur_fg && c->bg == fb_ctx.cur_bg &&
     c->attr == fb_ctx.cur_attr)
    return;
  c->cp    = cp;
  c->fg    = fb_ctx.cur_fg;
  c->bg    = fb_ctx.cur_bg;
  c->attr  = fb_ctx.cur_attr;
  c->dirty = 1;
  batch_add_rows(fb_ctx.cy, fb_ctx.cy);
}

/* Wrapping waits for the next character: a line that fills the screen width
 * exactly is not followed by an empty one. */
void put_cp_at_cursor(u32 cp)
{
  if(fb_ctx.cx >= fb_ctx.cols) {
    fb_ctx.cx = 0;
    line_feed();
  }
  commit_cell_at(cell_at(fb_ctx.cx, fb_ctx.cy), cp);
  fb_ctx.last_cp = cp;
  fb_ctx.cx++;
}
