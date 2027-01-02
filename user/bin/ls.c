/**
 * @file ls.c
 * @brief List a directory, in columns.
 */

#include <dirent.h>
#include <errno.h>
#include <grendizer.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <theme.h>
#include <unistd.h>

#define COL_GAP 2

typedef struct
{
  char *name; /* with a '/' at the end for a directory */
  bool  is_dir;
} entry_t;

static struct
{
  entry_t *items;
  int      count;
} list;

static int compare(const void *a, const void *b)
{
  const entry_t *x = a;
  const entry_t *y = b;
  if(x->is_dir != y->is_dir)
    return x->is_dir ? -1 : 1;
  return strcmp(x->name, y->name);
}

static void *allocate(void *old, size_t size)
{
  void *mem = realloc(old, size);
  if(!mem) {
    (void)fprintf(stderr, "ls: out of memory\n");
    exit(1);
  }
  return mem;
}

static void add(const char *name, bool is_dir)
{
  size_t len  = strlen(name);
  char  *copy = allocate(NULL, len + 2);
  (void)snprintf(copy, len + 2, "%s%s", name, is_dir ? "/" : "");
  list.items = allocate(list.items, ((size_t)list.count + 1) * sizeof(entry_t));
  list.items[list.count++] = (entry_t) {copy, is_dir};
}

static int terminal_width(void)
{
  struct winsize ws;
  if(ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
    return ws.ws_col;
  return 80;
}

/* Each column is filled from top to bottom. */
static void print(int terminal)
{
  int width = 0;
  for(int i = 0; i < list.count; i++) {
    int len = (int)strlen(list.items[i].name);
    width   = len > width ? len : width;
  }
  width += COL_GAP;
  int cols = terminal / width;
  if(cols < 1)
    cols = 1;
  int rows = (list.count + cols - 1) / cols;
  for(int row = 0; row < rows; row++) {
    for(int i = row; i < list.count; i += rows) {
      const entry_t *entry = &list.items[i];
      bool           last  = i + rows >= list.count;
      printf(
          "%s%-*s" THEME_ANSI_RESET,
          entry->is_dir ? THEME_ANSI_PRIMARY_B : THEME_ANSI_TEXT,
          last ? 0 : width, entry->name
      );
    }
    printf("\n");
  }
}

int main(int argc, char *argv[])
{
  int    show_all = 0;
  int    one_col  = 0;
  gr_opt opts[]   = {
      GR_FLAG('a', "all", &show_all, "Do not ignore entries starting with ."),
      GR_FLAG('1', "one", &one_col, "One entry per line"), GR_END
  };
  gr_spec spec =
      {.program = "ls", .usage = "[options] [path]", .options = opts};
  gr_rest rest;
  int     rc = gr_parse(&spec, argc, argv, &rest, NULL, 0);
  if(rc != GR_OK)
    return (rc == GR_HELP) ? 0 : 1;

  const char *path = rest.argc > 0 ? rest.argv[0] : ".";
  DIR        *dir  = opendir(path);
  if(!dir) {
    (void)fprintf(stderr, "ls: %s: %s\n", path, strerror(errno));
    return 1;
  }

  const struct dirent *found;
  while((found = readdir(dir)) != NULL) {
    if(show_all || found->d_name[0] != '.')
      add(found->d_name, found->d_type == DT_DIR);
  }
  closedir(dir);

  if(list.count > 0) {
    qsort(list.items, (size_t)list.count, sizeof(entry_t), compare);
    print(one_col ? 0 : terminal_width());
  }
  return 0;
}
