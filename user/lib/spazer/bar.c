/**
 * @file user/lib/spazer/bar.c
 * @brief Status bar on the last row of the screen.
 */

#include "internal.h"

#include <string.h>

static void put_slot(WINDOW *win, int x, const char *text)
{
  if(!text || x < 0)
    return;
  mvwaddstr(win, 0, x, text);
}

void spz_statusbar(const spz_bar_t *bar)
{
  if(!bar)
    return;
  int cols = COLS;
  int rows = LINES;
  if(rows < 1 || cols < 1)
    return;

  spz_style_t st =
      bar->style == SPZ_STYLE_NORMAL ? SPZ_STYLE_STATUS : bar->style;
  int    pair;
  chtype attr;
  spz_style_resolve(st, &pair, &attr);

  WINDOW *w = newwin(1, cols, rows - 1, 0);
  if(!w)
    return;

  wbkgd(w, COLOR_PAIR(pair) | attr);
  werase(w);
  wattron(w, COLOR_PAIR(pair) | attr);

  put_slot(w, 1, bar->left);

  if(bar->center) {
    int clen = (int)strlen(bar->center);
    int cx   = (cols - clen) / 2;
    if(cx > 0)
      put_slot(w, cx, bar->center);
  }

  if(bar->right) {
    int rlen = (int)strlen(bar->right);
    int rx   = cols - rlen - 1;
    if(rx > 0)
      put_slot(w, rx, bar->right);
  }

  wattroff(w, COLOR_PAIR(pair) | attr);
  wnoutrefresh(w);
  doupdate();
  delwin(w);
}
