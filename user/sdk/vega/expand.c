/**
 * @file sdk/vega/expand.c
 * @brief Variables, quotes and $ in the words.
 */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vega/internal/exec.h>
#include <vega/internal/expand.h>
#include <vega/internal/host.h>
#include <vega/internal/lexer.h>
#include <vega/internal/mem.h>
#include <vega/vega.h>

typedef struct var
{
  char       *name;
  char       *value;
  struct var *next;
} var_t;

static var_t *vars;
static int    last_status;

void          expand_set_status(int status)
{
  last_status = status;
}

static var_t *find_var(const char *name, size_t len)
{
  for(var_t *var = vars; var; var = var->next)
    if(strlen(var->name) == len && memcmp(var->name, name, len) == 0)
      return var;
  return NULL;
}

int vega_setvar(const char *name, const char *value)
{
  if(!name || !*name)
    return -1;
  /* Before the old value is freed: it can be the new one. */
  char  *copy = mem_text(value, strlen(value));
  var_t *var  = find_var(name, strlen(name));
  if(!var) {
    var       = mem_new(sizeof(*var));
    var->name = mem_text(name, strlen(name));
    var->next = vars;
    vars      = var;
  }
  free(var->value);
  var->value = copy;
  return 0;
}

typedef struct
{
  char  *data;
  size_t len;
  size_t size;
} buffer_t;

/* Room for more characters and the final zero. */
static void reserve(buffer_t *out, size_t more)
{
  if(out->data && out->len + more < out->size)
    return;
  out->size = (out->len + more + 1) * 2;
  out->data = mem_resize(out->data, out->size);
}

static void append(buffer_t *out, const char *text, size_t len)
{
  if(len == 0)
    return;
  reserve(out, len);
  memcpy(out->data + out->len, text, len);
  out->len += len;
}

static void append_var(buffer_t *out, const char *name, size_t len)
{
  if(len == 1 && (*name == '?' || *name == '$')) {
    char number[16];
    int  value  = *name == '?' ? last_status : (int)getpid();
    int  digits = snprintf(number, sizeof(number), "%d", value);
    append(out, number, (size_t)digits);
    return;
  }
  const var_t *var = find_var(name, len);
  if(var)
    append(out, var->value, strlen(var->value));
}

/* Output of a command, without the newlines at its end. */
static bool append_output(buffer_t *out, const char *command)
{
  int fds[2];
  if(pipe(fds) < 0)
    return false;
  pid_t pid = exec_fork();
  if(pid == 0) {
    close(fds[0]);
    dup2(fds[1], STDOUT_FILENO);
    close(fds[1]);
    _exit(vega_run(command));
  }
  close(fds[1]);

  size_t start = out->len;
  while(pid > 0) {
    reserve(out, 4096);
    ssize_t n = read(fds[0], out->data + out->len, 4096);
    if(n <= 0)
      break;
    out->len += (size_t)n;
  }
  close(fds[0]);
  if(pid < 0)
    return false;
  waitpid(pid, NULL, 0);
  while(out->len > start && out->data[out->len - 1] == '\n')
    out->len--;
  return true;
}

static bool has_closing_brace(const char *p)
{
  return p[strcspn(p, "}\"'\n")] == '}';
}

/* @p p is on the $. The result is what follows the expression. */
static const char *expand_dollar(buffer_t *out, const char *p)
{
  const char *name = p + 1;
  if(*name == '(') {
    const char *end = lex_skip(p);
    if(!end)
      return NULL;
    char *command = mem_text(p + 2, (size_t)(end - p) - 3);
    bool  done    = append_output(out, command);
    free(command);
    return done ? end : NULL;
  }
  if(*name == '{' && has_closing_brace(name)) {
    size_t len = strcspn(name, "}");
    append_var(out, name + 1, len - 1);
    return name + len + 1;
  }
  size_t len = 0;
  if(*name == '?' || *name == '$')
    len = 1;
  else if(!isdigit((unsigned char)*name))
    while(isalnum((unsigned char)name[len]) || name[len] == '_')
      len++;
  if(len == 0)
    append(out, "$", 1);
  else
    append_var(out, name, len);
  return name + len;
}

static bool at_braces(const char *p)
{
  return *p == '{' && has_closing_brace(p) &&
         (isalpha((unsigned char)p[1]) || strchr("_?$", p[1]));
}

static char *expand(const char *p, bool heredoc)
{
  buffer_t out    = {0};
  bool     quoted = heredoc; /* in "..." */
  while(p && *p) {
    if(*p == '"' && !heredoc) {
      quoted = !quoted;
      p++;
    } else if(*p == '\'' && !quoted) {
      size_t len = strcspn(p + 1, "'");
      append(&out, p + 1, len);
      p += len + 2;
    } else if(*p == '\\' && p[1] &&
              (!quoted || strchr(heredoc ? "\\$" : "\"\\$", p[1]))) {
      append(&out, p + 1, 1);
      p += 2;
    } else if(*p == '$') {
      p = expand_dollar(&out, p);
    } else if(quoted && at_braces(p)) {
      size_t len = strcspn(p, "}") - 1;
      append_var(&out, p + 1, len);
      p += len + 2;
    } else {
      append(&out, p++, 1);
    }
  }
  if(!p) {
    vega_error("cannot run a $(...)");
    free(out.data);
    return NULL;
  }
  reserve(&out, 0);
  out.data[out.len] = '\0';
  return out.data;
}

char *expand_word(const char *word)
{
  return expand(word, false);
}

char *expand_heredoc(const char *text)
{
  return expand(text, true);
}
