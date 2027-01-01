/* cc ncurses-demo.c -lncurses -ltinfo */
#include <curses.h>

int main(void)
{
  if(!initscr())
    return 1;
  raw();
  noecho();
  curs_set(0);
  mvprintw(2, 2, "ncurses on Alcor2 - any key to exit");
  refresh();
  (void)getch();
  endwin();
  return 0;
}
