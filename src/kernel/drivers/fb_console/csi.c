/**
 * @file src/kernel/drivers/fb_console/csi.c
 * @brief @c CSI sequence parser and dispatcher.
 *
 * Owns the @c CSI param parser shared with @c sgr.c, the per-final-byte
 * command helpers (cursor movement, erase, save/restore, REP, DEC private
 * modes), and the @ref handle_csi switch that drives them. The complementary
 * UTF-8 / ESC state machine and SGR colour handling live in @c ansi.c and
 * @c sgr.c respectively.
 */

#include <alcor2/kstdlib.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief Larger parameters are cut to this, far beyond any screen size. */
#define CSI_PARAM_MAX 9999

int csi_params(int *pv, int maxn)
{
  const char *p   = fb_ctx.esc_buf;
  const char *end = p + fb_ctx.esc_len - 1;
  int         np  = 0;
  if(p < end && *p == '?')
    p++;
  while(p < end && np < maxn) {
    int value = 0;
    for(; p < end && *p >= '0' && *p <= '9'; p++)
      if(value < CSI_PARAM_MAX)
        value = value * 10 + (*p - '0');
    pv[np++] = value < CSI_PARAM_MAX ? value : CSI_PARAM_MAX;
    if(p < end)
      p++;
  }
  return np;
}

/**
 * @brief First parameter of a sequence, 1 when missing or zero.
 *
 * @return First parameter or 1.
 */
static int csi_param1(void)
{
  int pv[8];
  int np = csi_params(pv, 8);
  if(np == 0 || pv[0] == 0)
    return 1;
  return pv[0];
}

/**
 * @brief Blank the inclusive rectangle [(y0, x0), (y1, x1)] using the current
 * SGR fg/bg.
 *
 * The part of the rectangle outside of the screen is ignored.
 *
 * @param y0  Top row (inclusive).
 * @param x0  Left column (inclusive).
 * @param y1  Bottom row (inclusive).
 * @param x1  Right column (inclusive).
 */
static void erase_rect(int y0, int x0, int y1, int x1)
{
  y0 = y0 < 0 ? 0 : y0;
  x0 = x0 < 0 ? 0 : x0;
  y1 = y1 >= fb_ctx.rows ? fb_ctx.rows - 1 : y1;
  x1 = x1 >= fb_ctx.cols ? fb_ctx.cols - 1 : x1;
  for(int y = y0; y <= y1; y++)
    for(int x = x0; x <= x1; x++) {
      fb_cell_t *c = cell_at(x, y);
      c->cp        = ' ';
      c->fg        = fb_ctx.cur_fg;
      c->bg        = fb_ctx.cur_bg;
      c->attr      = 0;
      c->dirty     = 1;
    }
  batch_add_rows(y0, y1);
}

/**
 * @brief @c CSI @c H / @c f - cursor position. Row and column are 1-based on
 * the wire; the cell grid is 0-based, so each gets a @c -1.
 */
static void csi_cup(void)
{
  int pv[4];
  int np  = csi_params(pv, 4);
  int row = (np >= 1 && pv[0] >= 1) ? pv[0] : 1;
  int col = (np >= 2 && pv[1] >= 1) ? pv[1] : 1;
  if(row > fb_ctx.rows)
    row = fb_ctx.rows;
  if(col > fb_ctx.cols)
    col = fb_ctx.cols;
  fb_ctx.cy = row - 1;
  fb_ctx.cx = col - 1;
}

/** @brief Capacity of the DEC private-mode param vector. */
#define DEC_PM_MAX_PARAMS 4

/**
 * @brief Apply one parsed DEC private-mode number with set/reset polarity.
 *
 * Only the modes the renderer honours are tracked: cursor visibility (25) and
 * application cursor keys (1). Mode @c ?1049 (alt screen) is ignored, there is
 * only one grid.
 *
 * @param mode  DEC private-mode number.
 * @param on    @c true for @c h (set), @c false for @c l (reset).
 */
static void dec_pm_apply(int mode, bool on)
{
  if(mode == DEC_PM_CURSOR_VISIBLE)
    fb_ctx.cursor_visible = (u8)(on ? 1u : 0u);
  else if(mode == DEC_PM_APP_CURSOR_KEYS)
    fb_ctx.app_cursor_keys = on;
}

/**
 * @brief @c CSI @c ?N @c h / @c CSI @c ?N @c l - DEC private mode set/reset.
 *
 * @param cmd  @c 'h' for set, @c 'l' for reset.
 */
static void csi_dec_private(char cmd)
{
  int pv[DEC_PM_MAX_PARAMS];
  int np = csi_params(pv, DEC_PM_MAX_PARAMS);
  for(int k = 0; k < np; k++)
    dec_pm_apply(pv[k], cmd == 'h');
}

/**
 * @brief @c CSI @c A/@c B/@c C/@c D - relative cursor motion, clamped to the
 *        grid edge.
 *
 * @param cmd  Final byte, one of @c A / @c B / @c C / @c D.
 */
static void csi_cursor_move(char cmd)
{
  int n = csi_param1();
  switch(cmd) {
  case 'A':
    fb_ctx.cy = (fb_ctx.cy >= n) ? (fb_ctx.cy - n) : 0;
    return;
  case 'D':
    fb_ctx.cx = (fb_ctx.cx >= n) ? (fb_ctx.cx - n) : 0;
    return;
  case 'B': {
    int mx = fb_ctx.rows - 1 - fb_ctx.cy;
    if(n > mx)
      n = mx;
    if(n > 0)
      fb_ctx.cy += n;
    return;
  }
  case 'C': {
    int mx = fb_ctx.cols - 1 - fb_ctx.cx;
    if(n > mx)
      n = mx;
    if(n > 0)
      fb_ctx.cx += n;
    return;
  }
  default:
    return;
  }
}

/**
 * @brief @c CSI @c G (CHA) / @c CSI @c d (VPA) - absolute column or row
 *        positioning. Both are 1-based on the wire and clamped to the grid.
 *
 * @param cmd  Final byte: @c G for column, @c d for row.
 */
static void csi_absolute_axis(char cmd)
{
  int n = csi_param1();
  if(cmd == 'G') {
    if(n > fb_ctx.cols)
      n = fb_ctx.cols;
    fb_ctx.cx = n - 1;
  } else { /* 'd' */
    if(n > fb_ctx.rows)
      n = fb_ctx.rows;
    fb_ctx.cy = n - 1;
  }
}

/**
 * @brief @c CSI @c J (ED) - erase in display (mode 0/1/2).
 *
 * Empty param defaults to mode 0 (cursor -> end of display). Unknown modes are
 * ignored.
 */
static void csi_erase_display(void)
{
  int pv[2];
  int np   = csi_params(pv, 2);
  int mode = (np > 0) ? pv[0] : 0;
  if(mode == 2) {
    erase_rect(0, 0, fb_ctx.rows - 1, fb_ctx.cols - 1);
  } else if(mode == 0) {
    erase_rect(fb_ctx.cy, fb_ctx.cx, fb_ctx.cy, fb_ctx.cols - 1);
    if(fb_ctx.cy < fb_ctx.rows - 1)
      erase_rect(fb_ctx.cy + 1, 0, fb_ctx.rows - 1, fb_ctx.cols - 1);
  } else if(mode == 1) {
    if(fb_ctx.cy > 0)
      erase_rect(0, 0, fb_ctx.cy - 1, fb_ctx.cols - 1);
    erase_rect(fb_ctx.cy, 0, fb_ctx.cy, fb_ctx.cx);
  }
}

/**
 * @brief @c CSI @c K (EL) - erase in line (mode 0/1/2).
 *
 * Same default + drop-unknown rule as @ref csi_erase_display.
 */
static void csi_erase_line(void)
{
  int pv[2];
  int np   = csi_params(pv, 2);
  int mode = (np > 0) ? pv[0] : 0;
  if(mode == 0)
    erase_rect(fb_ctx.cy, fb_ctx.cx, fb_ctx.cy, fb_ctx.cols - 1);
  else if(mode == 1)
    erase_rect(fb_ctx.cy, 0, fb_ctx.cy, fb_ctx.cx);
  else if(mode == 2)
    erase_rect(fb_ctx.cy, 0, fb_ctx.cy, fb_ctx.cols - 1);
}

/**
 * @brief @c CSI @c X (ECH) - erase Pn chars at the cursor, no cursor move.
 */
static void csi_erase_chars(void)
{
  int n  = csi_param1();
  int x1 = fb_ctx.cx + n - 1;
  if(x1 >= fb_ctx.cols)
    x1 = fb_ctx.cols - 1;
  erase_rect(fb_ctx.cy, fb_ctx.cx, fb_ctx.cy, x1);
}

/**
 * @brief Set the scrolling margins with CSI r (DECSTBM).
 *
 * Terminal rows start at 1 and both margins are inclusive. Omitted margins
 * default to the screen edges. Invalid regions reset to full screen. The cursor
 * returns to the origin.
 */
static void csi_set_scroll_region(void)
{
  int pv[2];
  int np  = csi_params(pv, 2);
  int top = (np > 0 && pv[0] > 0) ? pv[0] - 1 : 0;
  int bot = (np > 1 && pv[1] > 0) ? pv[1] - 1 : fb_ctx.rows - 1;

  if(top < 0)
    top = 0;
  if(bot >= fb_ctx.rows)
    bot = fb_ctx.rows - 1;
  if(top >= bot) {
    top = 0;
    bot = fb_ctx.rows - 1;
  }

  fb_ctx.scroll_top = top;
  fb_ctx.scroll_bot = bot;
  fb_ctx.cx         = 0;
  fb_ctx.cy         = 0;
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
    int        row = n > 0 ? bot - i : top + i;
    fb_cell_t *dst = cell_at(0, row);
    kmemcpy(
        dst, cell_at(0, n > 0 ? row - shift : row + shift),
        (size_t)fb_ctx.cols * sizeof(fb_cell_t)
    );
    for(int col = 0; col < fb_ctx.cols; col++)
      dst[col].dirty = 1;
  }
  if(n > 0)
    erase_rect(top, 0, top + shift - 1, fb_ctx.cols - 1);
  else
    erase_rect(bot - shift + 1, 0, bot, fb_ctx.cols - 1);
  batch_add_rows(top, bot);
}

/**
 * @brief @c CSI @c L (IL) and @c CSI @c M (DL) - insert or delete lines.
 *
 * The lines below the cursor move inside the scrolling region. Nothing happens
 * when the cursor is outside of it.
 *
 * @param direction  1 to insert, -1 to delete.
 */
static void csi_move_lines(int direction)
{
  if(fb_ctx.cy >= fb_ctx.scroll_top && fb_ctx.cy <= fb_ctx.scroll_bot)
    move_rows(fb_ctx.cy, fb_ctx.scroll_bot, direction * csi_param1());
}

/**
 * @brief @c CSI @c b (REP) - repeat the last emitted codepoint Pn times.
 *
 * No-op when no codepoint has been emitted yet - there is nothing to repeat.
 */
static void csi_repeat(void)
{
  if(fb_ctx.last_cp == 0)
    return;
  int n = csi_param1();
  for(int i = 0; i < n; i++)
    put_cp_at_cursor(fb_ctx.last_cp);
}

/** @brief @c CSI @c s - save cursor (paired with @c CSI @c u). */
static void csi_save_cursor(void)
{
  fb_ctx.saved_cx = fb_ctx.cx;
  fb_ctx.saved_cy = fb_ctx.cy;
}

/** @brief @c CSI @c u - restore cursor saved by @c CSI @c s. */
static void csi_restore_cursor(void)
{
  fb_ctx.cx = fb_ctx.saved_cx;
  fb_ctx.cy = fb_ctx.saved_cy;
}

void handle_csi(void)
{
  if(fb_ctx.esc_len < 1)
    return;
  char cmd = fb_ctx.esc_buf[fb_ctx.esc_len - 1];

  if(fb_ctx.esc_buf[0] == '?') {
    if(cmd == 'h' || cmd == 'l')
      csi_dec_private(cmd);
    return;
  }

  switch(cmd) {
  case 'A':
  case 'B':
  case 'C':
  case 'D':
    csi_cursor_move(cmd);
    break;
  case 'H':
  case 'f':
    csi_cup();
    break;
  case 'G':
  case 'd':
    csi_absolute_axis(cmd);
    break;
  case 'J':
    csi_erase_display();
    break;
  case 'K':
    csi_erase_line();
    break;
  case 'L':
    csi_move_lines(1);
    break;
  case 'M':
    csi_move_lines(-1);
    break;
  case 'X':
    csi_erase_chars();
    break;
  case 'm':
    csi_sgr();
    break;
  case 'b':
    csi_repeat();
    break;
  case 'r':
    csi_set_scroll_region();
    break;
  case 's':
    csi_save_cursor();
    break;
  case 'u':
    csi_restore_cursor();
    break;
  default:
    break;
  }
}
