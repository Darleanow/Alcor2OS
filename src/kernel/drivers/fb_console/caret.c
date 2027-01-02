/**
 * @file src/kernel/drivers/fb_console/caret.c
 * @brief Text caret (blinking block cursor) tracker for the framebuffer
 * console.
 *
 * "Caret" is the text cursor, "cursor" the mouse one (mouse.c).
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/**
 * @brief Cell currently displaying the inverted-block cursor.
 *
 * @c -1 means "no cursor on screen right now" - @ref caret_erase short-circuits
 * on that sentinel. May lag behind @c fb_ctx.cx / @c fb_ctx.cy.
 */
static int s_drawn_x = -1;
static int s_drawn_y = -1;

/* Does nothing when the caret is not on screen. */
void caret_erase(void)
{
  if(s_drawn_x < 0 || s_drawn_y < 0)
    return;
  if(fb_ctx.cells && s_drawn_y < fb_ctx.rows && s_drawn_x < fb_ctx.cols)
    blit_cell(s_drawn_x, s_drawn_y);
  s_drawn_x = -1;
  s_drawn_y = -1;
}

void caret_paint(void)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  if(!fb_ctx.cursor_visible || !fb_ctx.blink_on)
    return;
  int x = fb_ctx.cx;
  int y = fb_ctx.cy;
  if(x >= fb_ctx.cols)
    x = fb_ctx.cols - 1;
  if(y >= fb_ctx.rows)
    y = fb_ctx.rows - 1;
  if(x < 0 || y < 0)
    return;

  fb_cell_t *cell     = cell_at(x, y);
  u32        saved_fg = cell->fg;
  u32        saved_bg = cell->bg;
  u16        saved_at = cell->attr;

  cell->fg   = saved_bg;
  cell->bg   = saved_fg;
  cell->attr = 0;
  blit_cell(x, y);
  cell->fg   = saved_fg;
  cell->bg   = saved_bg;
  cell->attr = saved_at;

  s_drawn_x = x;
  s_drawn_y = y;
}

void caret_refresh(void)
{
  caret_erase();
  caret_paint();
}

void caret_clear_drawn(void)
{
  s_drawn_x = -1;
  s_drawn_y = -1;
}

void caret_invalidate_in_batch(void)
{
  if(s_drawn_x < 0 || s_drawn_y < 0)
    return;
  fb_cell_t *cc = cell_at(s_drawn_x, s_drawn_y);
  cc->dirty     = 1;
  batch_add_rows(s_drawn_y, s_drawn_y);
  s_drawn_x = -1;
  s_drawn_y = -1;
}
