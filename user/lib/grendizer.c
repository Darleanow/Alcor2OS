/**
 * @file grendizer.c
 * @brief Command line parsing: options, subcommands and their help.
 */

#include <grendizer.h>

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/** @brief Widest left column of the help, longer names stick out. */
#define OPTION_COLUMN  32
#define COMMAND_COLUMN 24

/** @brief Where the error messages go, stderr without a buffer. */
typedef struct
{
  const char *prog;
  char       *buf;
  size_t      cap;
} gr__errors;

/** @brief Report "program: message". @return ::GR_ERR, for the caller. */
[[gnu::format(__printf__, 2, 3)]]
static int gr__fail(const gr__errors *err, const char *fmt, ...)
{
  char    line[256];
  bool    print = !err->buf || err->cap == 0;
  char   *buf   = print ? line : err->buf;
  size_t  cap   = print ? sizeof line : err->cap;
  va_list args;

  size_t  len = (size_t)snprintf(buf, cap, "%s: ", err->prog);
  va_start(args, fmt);
  if(len < cap)
    len += (size_t)vsnprintf(buf + len, cap - len, fmt, args);
  va_end(args);
  if(len >= cap && cap > 4)
    memcpy(buf + cap - 4, "...", 4);

  if(print) {
    (void)fputs(buf, stderr);
    (void)fputc('\n', stderr);
  }
  return GR_ERR;
}

const char *gr_basename(const char *path)
{
  if(!path || !*path)
    return ".";
  const char *slash = strrchr(path, '/');
  if(!slash)
    return path;
  return slash[1] ? slash + 1 : ".";
}

/** @brief @p name if it is set, else the one of @p argv0. */
static const char *gr__progname(const char *name, const char *argv0)
{
  if(name && *name)
    return name;
  return argv0 && *argv0 ? gr_basename(argv0) : "program";
}

static const gr_opt *gr__by_short(const gr_opt *opts, char key)
{
  for(; opts->kind != GR_KIND_END; opts++)
    if(opts->short_name == key)
      return opts;
  return NULL;
}

static const gr_opt *
    gr__by_long(const gr_opt *opts, const char *name, size_t len)
{
  for(; opts->kind != GR_KIND_END; opts++)
    if(opts->long_name && strlen(opts->long_name) == len &&
       memcmp(opts->long_name, name, len) == 0)
      return opts;
  return NULL;
}

static bool gr__takes_value(const gr_opt *o)
{
  return o->kind != GR_KIND_FLAG && o->kind != GR_KIND_COUNT;
}

/** @brief Store @p val, which the user gave to the option called @p name. */
static int gr__store(
    const gr_opt *o, const char *val, const gr__errors *err, const char *name
)
{
  char *end = NULL;

  errno = 0;
  switch(o->kind) {
  case GR_KIND_FLAG:
    *(int *)o->storage = 1;
    return GR_OK;
  case GR_KIND_COUNT:
    ++*(int *)o->storage;
    return GR_OK;
  case GR_KIND_STR:
    *(const char **)o->storage = val;
    return GR_OK;
  case GR_KIND_INT:
    *(long *)o->storage = strtol(val, &end, 10);
    break;
  case GR_KIND_UINT:
    if(*val == '-')
      return gr__fail(err, "%s: '%s' is negative", name, val);
    *(unsigned long *)o->storage = strtoul(val, &end, 10);
    break;
  case GR_KIND_FLOAT:
    *(double *)o->storage = strtod(val, &end);
    break;
  case GR_KIND_END:
    return GR_ERR;
  }
  if(end == val || *end)
    return gr__fail(err, "%s: '%s' is not a number", name, val);
  if(errno == ERANGE)
    return gr__fail(err, "%s: '%s' is out of range", name, val);
  return GR_OK;
}

/** @brief Write "-o, --output PATH". @return Its length. */
static int gr__option_text(const gr_opt *o, char *buf, size_t cap)
{
  const char  key[] = {'-', o->short_name, '\0'};
  const char *hint  = o->value_hint && *o->value_hint ? o->value_hint : "VALUE";
  bool        value = gr__takes_value(o);
  bool        both  = o->short_name && o->long_name;

  return snprintf(
      buf, cap, "%s%s%s%s%s%s", o->short_name ? key : "", both ? ", " : "",
      o->long_name ? "--" : "", o->long_name ? o->long_name : "",
      value ? " " : "", value ? hint : ""
  );
}

void gr_usage(const gr_spec *spec, FILE *stream)
{
  char text[80];
  int  column = 0;

  if(!stream)
    stream = stdout;
  (void)fprintf(
      stream, "Usage: %s %s\n",
      spec->program && *spec->program ? spec->program : "PROGRAM",
      spec->usage && *spec->usage ? spec->usage : "[options]"
  );

  for(const gr_opt *o = spec->options; o->kind != GR_KIND_END; o++) {
    int len = gr__option_text(o, text, sizeof text);
    if(len > column)
      column = len < OPTION_COLUMN ? len : OPTION_COLUMN;
  }
  if(column > 0)
    (void)fprintf(stream, "\nOptions:\n");
  for(const gr_opt *o = spec->options; o->kind != GR_KIND_END; o++) {
    (void)gr__option_text(o, text, sizeof text);
    (void)fprintf(stream, "  %-*s  %s\n", column, text, o->help ? o->help : "");
  }

  if(spec->epilog && *spec->epilog)
    (void)fprintf(stream, "\n%s\n", spec->epilog);
}

/**
 * @brief Parse "--name", "--name=value" or "--name value".
 * @param next  The argument that follows, NULL at the end.
 * @param used  Set if @p next is the value.
 * @return ::GR_OK, ::GR_ERR or ::GR_HELP.
 */
static int gr__long_option(
    const gr_opt *opts, const char *arg, const char *next, bool *used,
    const gr__errors *err
)
{
  const char   *eq  = strchr(arg, '=');
  int           len = eq ? (int)(eq - arg) : (int)strlen(arg);
  const gr_opt *o   = gr__by_long(opts, arg + 2, (size_t)len - 2);

  if(!o && strcmp(arg, "--help") == 0)
    return GR_HELP;
  if(!o)
    return gr__fail(err, "unknown option '%.*s'", len, arg);
  if(!gr__takes_value(o) && eq)
    return gr__fail(err, "option '%.*s' does not take a value", len, arg);

  const char *val = eq ? eq + 1 : NULL;
  if(gr__takes_value(o) && !val) {
    if(!next)
      return gr__fail(err, "option '%s' requires a value", arg);
    val   = next;
    *used = true;
  }
  char name[80];
  (void)snprintf(name, sizeof name, "%.*s", len, arg);
  return gr__store(o, val, err, name);
}

/** @brief Parse "-abc", "-ovalue" or "-o value", see ::gr__long_option. */
static int gr__short_options(
    const gr_opt *opts, const char *arg, const char *next, bool *used,
    const gr__errors *err
)
{
  if(strcmp(arg, "-h") == 0 && !gr__by_short(opts, 'h'))
    return GR_HELP;

  for(const char *p = arg + 1; *p; p++) {
    const char    name[] = {'-', *p, '\0'};
    const gr_opt *o      = gr__by_short(opts, *p);
    if(!o)
      return gr__fail(err, "unknown option '%s'", name);
    if(!gr__takes_value(o)) {
      (void)gr__store(o, NULL, err, name);
      continue;
    }

    const char *val = p + 1;
    if(!*val) {
      if(!next)
        return gr__fail(err, "option '%s' requires a value", name);
      val   = next;
      *used = true;
    }
    return gr__store(o, val, err, name);
  }
  return GR_OK;
}

int gr_parse(
    const gr_spec *spec, int argc, char **argv, gr_rest *rest, char *errbuf,
    size_t errcap
)
{
  gr__errors err = {"gr_parse", errbuf, errcap};
  if(!spec || !argv || !rest || argc < 1)
    return gr__fail(&err, "bad argument");
  err.prog = gr__progname(spec->program, argv[0]);

  /* The positional arguments move to the front of argv. */
  int  count   = 0;
  bool options = true;
  for(int i = 1; i < argc; i++) {
    char *arg = argv[i];
    if(!options || arg[0] != '-' || arg[1] == '\0') {
      argv[++count] = arg;
      continue;
    }
    if(strcmp(arg, "--") == 0) {
      options = false;
      continue;
    }

    const char *next = i + 1 < argc ? argv[i + 1] : NULL;
    bool        used = false;
    int         rc   = arg[1] == '-'
                           ? gr__long_option(spec->options, arg, next, &used, &err)
                           : gr__short_options(spec->options, arg, next, &used, &err);
    if(rc == GR_HELP) {
      gr_spec named = *spec;
      named.program = err.prog;
      gr_usage(&named, stdout);
    }
    if(rc != GR_OK)
      return rc;
    if(used)
      i++;
  }

  if(count < argc - 1)
    argv[count + 1] = NULL;
  rest->argc = count;
  rest->argv = count > 0 ? argv + 1 : NULL;
  return GR_OK;
}

static const gr_cmd *gr__find_cmd(const gr_cmd *parent, const char *name)
{
  for(size_t i = 0; i < parent->child_count; i++) {
    const gr_cmd *cmd = &parent->children[i];
    if(cmd->name && strcmp(cmd->name, name) == 0)
      return cmd;
  }
  return NULL;
}

/** @brief Print the help of @p cmd, @p path is the program and its parents. */
static void gr__print_cmd(const gr_cmd *cmd, const char *path)
{
  bool group = cmd->child_count > 0;
  (void)printf(
      "Usage: %s %s\n", path, group ? "<command> [...]" : "[arguments]"
  );
  if(cmd->summary)
    (void)printf("\n%s\n", cmd->summary);
  if(cmd->details)
    (void)printf("\n%s\n", cmd->details);
  if(!group)
    return;

  int column = 0;
  for(size_t i = 0; i < cmd->child_count; i++) {
    int len = cmd->children[i].name ? (int)strlen(cmd->children[i].name) : 0;
    if(len > column)
      column = len < COMMAND_COLUMN ? len : COMMAND_COLUMN;
  }
  (void)printf("\nCommands:\n");
  for(size_t i = 0; i < cmd->child_count; i++) {
    const gr_cmd *child = &cmd->children[i];
    if(child->name)
      (void)printf(
          "  %-*s  %s\n", column, child->name,
          child->summary ? child->summary : ""
      );
  }
  (void)printf("\nRun '%s help <command>' for details.\n", path);
}

int gr_dispatch(const gr_app *app, int argc, char **argv)
{
  if(!app || !argv || !app->commands || app->command_count == 0) {
    (void)fputs("gr_dispatch: bad argument\n", stderr);
    return 2;
  }

  const char  *prog = gr__progname(app->program, argc > 0 ? argv[0] : NULL);
  const gr_cmd root = {
      .summary     = app->blurb,
      .children    = app->commands,
      .child_count = app->command_count,
  };
  const gr_cmd *cmd  = &root;
  bool          help = false;
  char          path[256];
  (void)snprintf(path, sizeof path, "%s", prog);

  int i = 1;
  for(; i < argc && cmd->child_count > 0; i++) {
    if(strcmp(argv[i], "help") == 0 || strcmp(argv[i], "--help") == 0) {
      help = true;
      continue;
    }
    cmd = gr__find_cmd(cmd, argv[i]);
    if(!cmd) {
      (void)fprintf(
          stderr, "%s: unknown command '%s'\nRun '%s help' for usage.\n", prog,
          argv[i], prog
      );
      return 2;
    }
    size_t len = strlen(path);
    (void)snprintf(path + len, sizeof path - len, " %s", cmd->name);
  }

  if(help && i < argc) {
    (void)fprintf(stderr, "%s: '%s' has no subcommands\n", prog, path);
    return 2;
  }
  if(i < argc && (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0))
    help = true;
  if(help || cmd->child_count > 0) {
    gr__print_cmd(cmd, path);
    return 0;
  }
  if(!cmd->run) {
    (void)fprintf(stderr, "%s: '%s' does nothing\n", prog, path);
    return 2;
  }
  return cmd->run(app->userdata, i < argc ? argc - i : 0, argv + i);
}
