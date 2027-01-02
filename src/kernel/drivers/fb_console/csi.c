/**
 * @file src/kernel/drivers/fb_console/csi.c
 * @brief @c CSI sequences: cursor, erase, scroll and modes.
 *
 * Colours are in sgr.c, the rest of the parser in ansi.c.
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

/** @brief First parameter of a sequence, 1 when missing or zero. */
static int csi_param1(void)
{
  int pv[8];
  int np = csi_params(pv, 8);
  if(np == 0 || pv[0] == 0)
    return 1;
  return pv[0];
}

/* CSI H, CSI f: move to a row and a column, which start at 1. */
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

#define DEC_PM_MAX_PARAMS 4

/* ?1049 (second screen) is ignored: there is only one grid. */
static void dec_pm_apply(int mode, bool on)
{
  if(mode == DEC_PM_CURSOR_VISIBLE)
    fb_ctx.cursor_visible = on;
  else if(mode == DEC_PM_APP_CURSOR_KEYS)
    fb_ctx.app_cursor_keys = on;
}

static void csi_dec_private(char cmd)
{
  int pv[DEC_PM_MAX_PARAMS];
  int np = csi_params(pv, DEC_PM_MAX_PARAMS);
  for(int k = 0; k < np; k++)
    dec_pm_apply(pv[k], cmd == 'h');
}

/* CSI A, B, C, D: up, down, right, left. */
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

/* CSI G: column, CSI d: row. */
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

/* CSI J. 0: from the cursor, 1: up to the cursor, 2: everything. */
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

/* CSI K: same as J, in the line. */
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

/* CSI X: blank characters without moving. */
static void csi_erase_chars(void)
{
  int n  = csi_param1();
  int x1 = fb_ctx.cx + n - 1;
  if(x1 >= fb_ctx.cols)
    x1 = fb_ctx.cols - 1;
  erase_rect(fb_ctx.cy, fb_ctx.cx, fb_ctx.cy, x1);
}

/* CSI r: an invalid region is the full screen. */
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

/* CSI L (1) and CSI M (-1): insert or delete lines, inside of the scrolling
 * region only. */
static void csi_move_lines(int direction)
{
  if(fb_ctx.cy >= fb_ctx.scroll_top && fb_ctx.cy <= fb_ctx.scroll_bot)
    move_rows(fb_ctx.cy, fb_ctx.scroll_bot, direction * csi_param1());
}

/* CSI b: repeat the last character. */
static void csi_repeat(void)
{
  if(fb_ctx.last_cp == 0)
    return;
  int n = csi_param1();
  for(int i = 0; i < n; i++)
    put_cp_at_cursor(fb_ctx.last_cp);
}

static void csi_save_cursor(void)
{
  fb_ctx.saved_cx = fb_ctx.cx;
  fb_ctx.saved_cy = fb_ctx.cy;
}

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
