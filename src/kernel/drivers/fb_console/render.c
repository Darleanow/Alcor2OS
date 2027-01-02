/**
 * @file src/kernel/drivers/fb_console/render.c
 * @brief Draws the cells that differ from what the screen shows.
 *
 * The console remembers the content of each cell on the screen and compares:
 * nothing else has to say what changed, and the video memory is never read,
 * which is very slow on real hardware.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief What to draw for a cell: blink, reverse and caret are resolved. */
static fb_cell_t visible_cell(const fb_cell_t *source, bool caret)
{
  fb_cell_t cell = *source;
  if((cell.attr & FB_ATTR_BLINK) && !fb_ctx.blink_on)
    cell.cp = ' ';
  bool reverse = (cell.attr & FB_ATTR_REVERSE) != 0;
  if(reverse != caret) {
    u32 fg  = cell.fg;
    cell.fg = cell.bg;
    cell.bg = fg;
  }
  cell.attr &= ~(FB_ATTR_BLINK | FB_ATTR_REVERSE);
  if(cell.cp == ' ' && !(cell.attr & FB_ATTR_UNDERLINE)) { /* no ink */
    cell.fg   = cell.bg;
    cell.attr = 0;
  }
  return cell;
}

static bool same_cell(const fb_cell_t *a, const fb_cell_t *b)
{
  return a->cp == b->cp && a->fg == b->fg && a->bg == b->bg &&
         a->attr == b->attr;
}

void forget_cells(int x0, int y0, int x1, int y1)
{
  for(int y = y0 < 0 ? 0 : y0; y <= y1 && y < fb_ctx.rows; y++)
    for(int x = x0 < 0 ? 0 : x0; x <= x1 && x < fb_ctx.cols; x++)
      fb_ctx.shown[y * fb_ctx.cols + x].cp = CP_UNKNOWN;
}

void forget_screen(void)
{
  clear_framebuffer();
  forget_cells(0, 0, fb_ctx.cols - 1, fb_ctx.rows - 1);
  arrow_forget();
}

void render(void)
{
  bool caret   = fb_ctx.cursor_visible && fb_ctx.blink_on && fb_ctx.view == 0;
  int  caret_x = fb_ctx.cx < fb_ctx.cols ? fb_ctx.cx : fb_ctx.cols - 1;

  bool draw_arrow  = arrow_begin();
  fb_cell_t *shown = fb_ctx.shown;
  for(int y = 0; y < fb_ctx.rows; y++) {
    const fb_cell_t *row = cell_at(0, y - fb_ctx.view);
    for(int x = 0; x < fb_ctx.cols; x++, shown++) {
      fb_cell_t cell =
          visible_cell(&row[x], caret && y == fb_ctx.cy && x == caret_x);
      if(same_cell(&cell, shown))
        continue;
      *shown = cell;
      draw_cell(&cell, x, y);
      draw_arrow |= arrow_covers(x, y);
    }
  }
  if(draw_arrow)
    arrow_draw();
}
