/**
 * @file user/lib/spazer/widgets.c
 * @brief Draws a label.
 */

#include "internal.h"

void spz_label(WINDOW *win, int y, int x, const char *text, spz_style_t style)
{
  if(!win || !text)
    return;
  int    pair;
  chtype attr;
  spz_style_resolve(style, &pair, &attr);
  wattron(win, COLOR_PAIR(pair) | attr);
  mvwaddstr(win, y, x, text);
  wattroff(win, COLOR_PAIR(pair) | attr);
}
