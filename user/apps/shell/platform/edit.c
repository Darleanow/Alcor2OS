/**
 * @file platform/edit.c
 * @brief Editor of the command line: cursor, history and completion.
 */

#include <curses.h>
#include <shell/shell.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <theme.h>
#include <unistd.h>

#define CTRL(letter) ((letter) & 0x1f)
#define KEY_DELETE   0x7f

typedef struct
{
  char       *text;
  int         len;
  int         cursor; /* offset in text, in bytes */
  int         size;
  const char *prompt;
  int         prompt_cols;
  int         history; /* entry on display, the last + 1 for a new line */
  bool        listed;  /* a second tab lists the candidates */
} line_t;

static WINDOW *s_input_pad;

/* Keys are read from an off-screen pad: reading from stdscr would refresh it,
 * and erase what write() printed. */
int sh_edit_init(void)
{
  s_input_pad = newpad(1, 256);
  if(!s_input_pad)
    return -1;
  keypad(s_input_pad, TRUE);
  intrflush(s_input_pad, FALSE);
  return 0;
}

static bool is_continuation(char c)
{
  return ((unsigned char)c & 0xC0u) == 0x80u;
}

/* Columns of the first @p len bytes, without the ESC[...m sequences. */
static int columns(const char *s, int len)
{
  int cols = 0;
  for(int i = 0; i < len; i++) {
    if(s[i] == '\033') {
      while(i < len && s[i] != 'm')
        i++;
    } else if(!is_continuation(s[i])) {
      cols++;
    }
  }
  return cols;
}

static void redraw_line(const line_t *line)
{
  sh_puts("\r\033[K");
  sh_puts(line->prompt);
  sh_puts(line->text);
  sh_puts("\r");
  int col = line->prompt_cols + columns(line->text, line->cursor);
  if(col > 0) {
    char move[16];
    (void)snprintf(move, sizeof(move), "\033[%dC", col);
    sh_puts(move);
  }
}

static int previous_char(const line_t *line)
{
  int i = line->cursor;
  if(i > 0)
    i--;
  while(i > 0 && is_continuation(line->text[i]))
    i--;
  return i;
}

static int next_char(const line_t *line)
{
  int i = line->cursor;
  if(i < line->len)
    i++;
  while(i < line->len && is_continuation(line->text[i]))
    i++;
  return i;
}

static void move_cursor(line_t *line, int to)
{
  line->cursor = to;
  redraw_line(line);
}

static void remove_text(line_t *line, int from, int to)
{
  memmove(line->text + from, line->text + to, (size_t)(line->len - to) + 1);
  line->len -= to - from;
  move_cursor(line, from);
}

static void insert_text(line_t *line, const char *s, int len)
{
  if(line->len + len >= line->size)
    return;
  char *at = line->text + line->cursor;
  memmove(at + len, at, (size_t)(line->len - line->cursor) + 1);
  memcpy(at, s, (size_t)len);
  line->len += len;
  move_cursor(line, line->cursor + len);
}

static void show_history(line_t *line, int entry)
{
  if(entry < 0 || entry > sh_hist_count())
    return;
  const char *text = sh_hist_at(entry);
  (void)snprintf(line->text, (size_t)line->size, "%s", text ? text : "");
  line->history = entry;
  line->len     = (int)strlen(line->text);
  move_cursor(line, line->len);
}

/* Last part of a path, with its '/' for a directory. */
static const char *last_part(const char *path)
{
  const char *name = path;
  for(const char *p = path; *p; p++)
    if(*p == '/' && p[1])
      name = p + 1;
  return name;
}

/* In columns, like ls. */
static void list_candidates(const line_t *line, const comp_result_t *comp)
{
  int width = 0;
  for(int i = 0; i < comp->count; i++) {
    int len = (int)strlen(last_part(comp->entries[i]));
    width   = len > width ? len : width;
  }
  int cols = (COLS > 0 ? COLS : 80) / (width + 2);
  cols     = cols > 0 ? cols : 1;
  int rows = (comp->count + cols - 1) / cols;

  for(int row = 0; row < rows; row++) {
    sh_puts("\n");
    for(int i = row; i < comp->count; i += rows) {
      const char *name   = last_part(comp->entries[i]);
      bool        is_dir = strchr(name, '/') != NULL;
      char        cell[COMP_NAME_MAX + 32];
      (void)snprintf(
          cell, sizeof(cell), "%s%-*s" THEME_ANSI_RESET,
          is_dir ? THEME_ANSI_PRIMARY_B : THEME_ANSI_SUCCESS_B,
          i + rows < comp->count ? width + 2 : 0, name
      );
      sh_puts(cell);
    }
  }
  sh_puts("\n");
  redraw_line(line);
}

/* A tab adds what all the candidates have in common, a second one lists them.
 */
static void complete(line_t *line)
{
  int start = line->cursor;
  while(start > 0 && line->text[start - 1] != ' ')
    start--;
  bool is_command = (int)strspn(line->text, " ") >= start;

  char prefix[MAX_CMD_LEN];
  int  len = line->cursor - start;
  (void)snprintf(prefix, sizeof(prefix), "%.*s", len, line->text + start);

  comp_result_t comp;
  sh_complete(prefix, is_command, &comp);
  if(line->listed && comp.count > 1) {
    list_candidates(line, &comp);
    line->listed = false;
    return;
  }
  line->listed = comp.count > 1;

  int common = (int)strlen(comp.common);
  if(common > len)
    insert_text(line, comp.common + len, common - len);
  if(comp.count == 1 && comp.common[common - 1] != '/')
    insert_text(line, " ", 1);
}

static bool is_text(int key)
{
  return (key >= ' ' && key < KEY_DELETE) || (key >= 0x80 && key <= 0xff);
}

int sh_read_line(char *buf, size_t cap, const char *prompt)
{
  line_t line = {
      .text        = buf,
      .size        = (int)cap,
      .prompt      = prompt,
      .prompt_cols = columns(prompt, (int)strlen(prompt)),
      .history     = sh_hist_count(),
  };
  buf[0] = '\0';
  sh_puts(prompt);

  for(;;) {
    int key = wgetch(s_input_pad);
    if(key == '\t') {
      complete(&line);
      continue;
    }
    if(key == ERR)
      continue;
    line.listed = false;

    switch(key) {
    case '\n':
    case '\r':
    case KEY_ENTER:
      sh_puts("\n");
      return line.len;
    case CTRL('c'):
      sh_puts("^C\n");
      buf[0] = '\0';
      return RL_INTERRUPT;
    case CTRL('d'):
      if(line.len == 0)
        return RL_EOF;
      break;
    case CTRL('l'):
      return RL_CLEAR;
    case KEY_DELETE:
    case '\b':
    case KEY_BACKSPACE:
      remove_text(&line, previous_char(&line), line.cursor);
      break;
    case KEY_DC:
      remove_text(&line, line.cursor, next_char(&line));
      break;
    case KEY_LEFT:
      move_cursor(&line, previous_char(&line));
      break;
    case KEY_RIGHT:
      move_cursor(&line, next_char(&line));
      break;
    case KEY_HOME:
      move_cursor(&line, 0);
      break;
    case KEY_END:
      move_cursor(&line, line.len);
      break;
    case KEY_UP:
      show_history(&line, line.history - 1);
      break;
    case KEY_DOWN:
      show_history(&line, line.history + 1);
      break;
    default:
      if(is_text(key)) {
        char c = (char)key;
        insert_text(&line, &c, 1);
      }
      break;
    }
  }
}
