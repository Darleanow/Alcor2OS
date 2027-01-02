/**
 * @file io.c
 * @brief Output of the shell itself, written straight to the terminal.
 */

#include <shell/shell.h>
#include <string.h>
#include <unistd.h>

void sh_puts(const char *s)
{
  size_t n = strlen(s);
  while(n > 0) {
    ssize_t w = write(STDOUT_FILENO, s, n);
    if(w <= 0)
      return;
    s += w;
    n -= (size_t)w;
  }
}

void sh_clear(void)
{
  sh_puts("\033[2J\033[H");
}
