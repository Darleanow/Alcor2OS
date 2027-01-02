/**
 * @file sdk/vega/exec.c
 * @brief Runs the syntax tree.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vega/internal/exec.h>
#include <vega/internal/expand.h>
#include <vega/internal/host.h>
#include <vega/internal/mem.h>
#include <vega/vega.h>

extern char **environ;

enum
{
  STATUS_FAILED     = 1,
  STATUS_CANNOT_RUN = 126,
  STATUS_NOT_FOUND  = 127,
  STATUS_SIGNAL     = 128 /* plus the signal */
};

/* What a pipe holds without a reader. */
#define PIPE_CAPACITY 65536

static volatile sig_atomic_t interrupted;

/* Terminal to give to the commands, -1 in the children: what they start stays
 * in their process group. */
static int   terminal = -1;
static fn_t *functions;

static int   exec_node(const ast_t *node, bool in_child);

void         vega_interrupt(void)
{
  interrupted = 1;
}

void exec_clear_interrupt(void)
{
  interrupted = 0;
}

void vega_own_terminal(int fd)
{
  terminal = fd;
  (void)signal(SIGTTOU, SIG_IGN); /* sent to who takes the terminal back */
  (void)setpgid(0, 0);
  (void)tcsetpgrp(fd, getpgrp());
}

pid_t exec_fork(void)
{
  pid_t pid = fork();
  if(pid == 0)
    terminal = -1;
  return pid;
}

/* Start a child in the foreground, in the process group @p group or in its own
 * one if it is 0. The parent and the child both do it: none waits for the
 * other. */
static pid_t fork_job(pid_t group)
{
  int   tty = terminal;
  pid_t pid = exec_fork();
  if(pid < 0 || tty < 0)
    return pid;
  if(group == 0)
    group = pid ? pid : getpid();
  (void)setpgid(pid, group);
  (void)tcsetpgrp(tty, group);
  if(pid == 0) {
    (void)signal(SIGTTOU, SIG_DFL);
    (void)signal(SIGINT, SIG_DFL);
    if(interrupted) /* before that line */
      (void)raise(SIGINT);
  }
  return pid;
}

static void take_terminal(void)
{
  if(terminal >= 0)
    (void)tcsetpgrp(terminal, getpgrp());
}

static int wait_child(pid_t pid)
{
  int status;
  if(waitpid(pid, &status, 0) < 0)
    return STATUS_FAILED;
  if(!WIFSIGNALED(status))
    return WEXITSTATUS(status);
  if(WTERMSIG(status) == SIGINT)
    vega_interrupt();
  return STATUS_SIGNAL + WTERMSIG(status);
}

static bool move_fd(int from, int to)
{
  if(from == to)
    return true;
  bool done = dup2(from, to) >= 0;
  close(from);
  return done;
}

/* A text that does not fit in the pipe is written by a child, while the command
 * reads it. */
static bool give_text(const char *text, bool add_newline)
{
  int fds[2];
  if(pipe(fds) < 0)
    return false;
  size_t len   = strlen(text);
  pid_t  child = len < PIPE_CAPACITY ? -1 : exec_fork();
  if(child <= 0) {
    if(child == 0)
      close(fds[0]);
    (void)write(fds[1], text, len);
    if(add_newline)
      (void)write(fds[1], "\n", 1);
    if(child == 0)
      _exit(0);
  }
  close(fds[1]);
  return move_fd(fds[0], STDIN_FILENO);
}

static bool open_file(const char *path, redir_kind_t kind)
{
  int flags = O_RDONLY;
  if(kind != REDIR_IN)
    flags = O_WRONLY | O_CREAT | (kind == REDIR_APPEND ? O_APPEND : O_TRUNC);
  int fd = open(path, flags, 0644);
  if(fd < 0) {
    vega_error("%s: %s", path, strerror(errno));
    return false;
  }
  return move_fd(fd, kind == REDIR_IN ? STDIN_FILENO : STDOUT_FILENO);
}

static bool apply_redirs(const redir_t *redir)
{
  bool done = true;
  for(; redir && done; redir = redir->next) {
    if(redir->kind == REDIR_HEREDOC_RAW) {
      done = give_text(redir->target, false);
      continue;
    }
    bool  heredoc = redir->kind == REDIR_HEREDOC;
    char *target =
        heredoc ? expand_heredoc(redir->target) : expand_word(redir->target);
    if(!target)
      return false;
    if(heredoc || redir->kind == REDIR_HERESTRING)
      done = give_text(target, !heredoc);
    else
      done = open_file(target, redir->kind);
    free(target);
  }
  return done;
}

/* A name with a '/' is a path. */
static bool find_program(const char *name, char *path, size_t size)
{
  static const char *const dirs[] = {"/init/", "/bin/", "/usr/bin/"};
  size_t count = strchr(name, '/') ? 1 : sizeof(dirs) / sizeof(dirs[0]);
  for(size_t i = 0; i < count; i++) {
    const char *dir = strchr(name, '/') ? "" : dirs[i];
    int         len = snprintf(path, size, "%s%s", dir, name);
    struct stat st;
    if(len > 0 && (size_t)len < size && stat(path, &st) == 0 &&
       S_ISREG(st.st_mode))
      return true;
  }
  return false;
}

/* @p in_child  This process has nothing else to do: it becomes the program. */
static int run_program(char **argv, const redir_t *redirs, bool in_child)
{
  static char path[MAX_PATH];
  if(!find_program(argv[0], path, sizeof(path))) {
    (void)fprintf(stderr, "%s: command not found\n", argv[0]);
    return STATUS_NOT_FOUND;
  }
  pid_t pid = in_child ? 0 : fork_job(0);
  if(pid < 0) {
    vega_error("fork: %s", strerror(errno));
    return STATUS_FAILED;
  }
  if(pid > 0) {
    int status = wait_child(pid);
    take_terminal();
    return status;
  }

  if(!apply_redirs(redirs))
    _exit(STATUS_FAILED);
  argv[0] = path; /* clang finds its files from there */
  execve(path, argv, environ);
  vega_error("%s: %s", path, strerror(errno));
  _exit(STATUS_CANNOT_RUN);
}

static fn_t *find_function(const char *name)
{
  fn_t *fn = functions;
  while(fn && strcmp(fn->name, name) != 0)
    fn = fn->next;
  return fn;
}

static void define_function(fn_t *fn)
{
  fn_t **link = &functions;
  while(*link && strcmp((*link)->name, fn->name) != 0)
    link = &(*link)->next;
  fn_t *old = *link;
  if(old == fn)
    return;
  fn->owners++;
  fn->next = old ? old->next : NULL;
  *link    = fn;
  fn_release(old);
}

/* The parameters are global variables. The function can define itself again
 * while it runs. */
static int call_function(fn_t *fn, int argc, char **argv)
{
  for(int i = 0; i < fn->params.count; i++)
    (void)vega_setvar(fn->params.items[i], i + 1 < argc ? argv[i + 1] : "");
  fn->owners++;
  int status = exec_node(fn->body, false);
  fn_release(fn);
  return status;
}

static void restore_fd(int saved, int fd)
{
  if(saved < 0)
    close(fd); /* as it was */
  else
    (void)move_fd(saved, fd);
}

/* What does not need a process: a function, a builtin, or nothing at all when
 * there are only redirections. */
static int run_here(fn_t *fn, int argc, char **argv, const redir_t *redirs)
{
  int saved_in  = redirs ? dup(STDIN_FILENO) : -1;
  int saved_out = redirs ? dup(STDOUT_FILENO) : -1;
  int status    = STATUS_FAILED;
  if(apply_redirs(redirs)) {
    if(argc == 0)
      status = 0;
    else if(fn)
      status = call_function(fn, argc, argv);
    else
      status = vega_host->run_builtin(argc, argv);
  }
  if(redirs) {
    restore_fd(saved_in, STDIN_FILENO);
    restore_fd(saved_out, STDOUT_FILENO);
  }
  return status;
}

static int exec_command(const ast_t *node, bool in_child)
{
  const redir_t *redirs = node->u.cmd.redirs;
  int            argc   = node->u.cmd.argv.count;
  words_t        values = {0};
  for(int i = 0; i < argc; i++) {
    char *value = expand_word(node->u.cmd.argv.items[i]);
    if(!value) {
      words_free(&values);
      return STATUS_FAILED;
    }
    words_push(&values, value);
  }
  if(interrupted) { /* in a $(command) */
    words_free(&values);
    return STATUS_SIGNAL + SIGINT;
  }

  char  *name = argc > 0 ? values.items[0] : NULL;
  char **argv = values.items;
  fn_t  *fn   = name ? find_function(name) : NULL;
  int    status;
  if(name && !*name)
    status = 0; /* an empty variable */
  else if(!name || fn || vega_host->is_builtin(name))
    status = run_here(fn, argc, argv, redirs);
  else
    status = run_program(argv, redirs, in_child);

  if(status != 0 && node->u.cmd.fail_fast) {
    vega_error("'%s!' failed", name);
    exit(status);
  }
  words_free(&values);
  return status;
}

/* The status is the one of the last stage. */
static int exec_pipeline(const ast_t *node)
{
  int    count   = node->u.pipe.count;
  pid_t *pids    = mem_new((size_t)count * sizeof(*pids));
  int    started = 0;
  int    input   = -1;
  for(; started < count; started++) {
    int fds[2] = {-1, -1};
    if(started < count - 1 && pipe(fds) < 0)
      break;
    pid_t pid = fork_job(started ? pids[0] : 0);
    if(pid == 0) {
      if(input >= 0)
        (void)move_fd(input, STDIN_FILENO);
      if(fds[1] >= 0) {
        close(fds[0]);
        (void)move_fd(fds[1], STDOUT_FILENO);
      }
      _exit(exec_node(node->u.pipe.stages[started], true));
    }
    if(input >= 0)
      close(input);
    if(fds[1] >= 0)
      close(fds[1]);
    input = fds[0];
    if(pid < 0)
      break;
    pids[started] = pid;
  }
  if(started < count)
    vega_error("pipeline: %s", strerror(errno));
  if(input >= 0)
    close(input);

  int status = STATUS_FAILED;
  for(int i = 0; i < started; i++) {
    int stage = wait_child(pids[i]);
    if(i == count - 1)
      status = stage;
  }
  take_terminal();
  free(pids);
  return status;
}

static int exec_for(const ast_t *node)
{
  int status = 0;
  for(int i = 0; i < node->u.for_.words.count && !interrupted; i++) {
    char *value = expand_word(node->u.for_.words.items[i]);
    if(!value)
      return STATUS_FAILED;
    (void)vega_setvar(node->u.for_.name, value);
    free(value);
    status = exec_node(node->u.for_.body, false);
  }
  return status;
}

static int exec_while(const ast_t *node)
{
  int status = 0;
  while(exec_node(node->u.while_.cond, false) == 0 && !interrupted)
    status = exec_node(node->u.while_.body, false);
  return status;
}

static int exec_let(const ast_t *node)
{
  char *value = expand_word(node->u.let.value);
  if(!value)
    return STATUS_FAILED;
  (void)vega_setvar(node->u.let.name, value);
  free(value);
  return 0;
}

static int exec_by_kind(const ast_t *node, bool in_child)
{
  switch(node->kind) {
  case AST_CMD:
    return exec_command(node, in_child);
  case AST_AND:
  case AST_OR: {
    int status = exec_node(node->u.binop.left, false);
    if((status == 0) == (node->kind == AST_AND))
      status = exec_node(node->u.binop.right, false);
    return status;
  }
  case AST_SEQ:
    (void)exec_node(node->u.binop.left, false);
    return exec_node(node->u.binop.right, false);
  case AST_PIPE:
    return exec_pipeline(node);
  case AST_IF:
    if(exec_node(node->u.if_.cond, false) == 0)
      return exec_node(node->u.if_.then_body, false);
    return exec_node(node->u.if_.else_body, false);
  case AST_WHILE:
    return exec_while(node);
  case AST_FOR:
    return exec_for(node);
  case AST_FN:
    define_function(node->u.fn);
    return 0;
  case AST_LET:
    return exec_let(node);
  }
  return 0;
}

static int exec_node(const ast_t *node, bool in_child)
{
  if(!node)
    return 0;
  int status = interrupted ? 0 : exec_by_kind(node, in_child);
  if(interrupted)
    status = STATUS_SIGNAL + SIGINT;
  expand_set_status(status);
  return status;
}

int vega_exec(const ast_t *node)
{
  int status = exec_node(node, false);
  if(interrupted && terminal >= 0)
    (void)fputc('\n', stderr); /* leave the line of the ^C */
  return status;
}
