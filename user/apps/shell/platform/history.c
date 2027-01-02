/**
 * @file platform/history.c
 * @brief Bounded history ring for the shell's line editor.
 *
 * Oldest entry at index 0; newest at @c hist_count-1. UP/DOWN in
 * ::sh_read_line navigate a transient cursor into this list while editing.
 */

#include <shell/shell.h>
#include <stdlib.h>
#include <string.h>

#define HIST_MAX 128

static char *history[HIST_MAX];
static int   hist_count = 0;

/* The oldest entry goes once the list is full. */
void sh_hist_push(const char *line)
{
  if(!line || !line[0])
    return;
  if(hist_count > 0 && strcmp(history[hist_count - 1], line) == 0)
    return;
  char *copy = strdup(line);
  if(!copy)
    return;
  if(hist_count == HIST_MAX) {
    free(history[0]);
    memmove(history, history + 1, sizeof(history[0]) * (HIST_MAX - 1));
    hist_count--;
  }
  history[hist_count++] = copy;
}

int sh_hist_count(void)
{
  return hist_count;
}

const char *sh_hist_at(int idx)
{
  if(idx < 0 || idx >= hist_count)
    return NULL;
  return history[idx];
}
