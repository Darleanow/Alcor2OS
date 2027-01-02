/* Linked in every program, runs before main.
 *
 * Keys must reach getchar and ncurses one by one, so stdin has no buffer on a
 * terminal. ncurses needs the name of a terminal that it knows. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

__attribute__((constructor)) static void alcor2_stdio_tty_buffering(void)
{
  const char *t = getenv("TERM");
  if(!t || !t[0] || !strcmp(t, "unknown"))
    setenv("TERM", "xterm-256color", 1);

  if(!getenv("TERMINFO"))
    setenv("TERMINFO", "/usr/share/terminfo", 0);

  if(isatty(STDIN_FILENO))
    (void)setvbuf(stdin, NULL, _IONBF, 0);
}
