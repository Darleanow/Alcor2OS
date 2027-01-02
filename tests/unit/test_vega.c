/* Runs scripts for real, and compares what they print. */

#define _GNU_SOURCE /* pseudo terminals */

#include "test_common.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vega/host.h>
#include <vega/vega.h>

static char output[200000];

static bool is_builtin(const char *name)
{
  return strcmp(name, "args") == 0 || strcmp(name, "fail") == 0;
}

/* args prints each of its arguments in [], fail returns 3 */
static int run_builtin(int argc, char *const argv[])
{
  if(strcmp(argv[0], "fail") == 0)
    return 3;
  for(int i = 1; i < argc; i++)
    dprintf(STDOUT_FILENO, "[%s]", argv[i]);
  return 0;
}

static const vega_host_ops_t host = {is_builtin, run_builtin};

/* Run a script and fill output, with the errors in it. */
static int run(const char *script)
{
  char path[] = "/tmp/test_vega_XXXXXX";
  int  file   = mkstemp(path);
  unlink(path);
  int out = dup(STDOUT_FILENO), err = dup(STDERR_FILENO);
  dup2(file, STDOUT_FILENO);
  dup2(file, STDERR_FILENO);
  int status = vega_run(script);
  dup2(out, STDOUT_FILENO);
  dup2(err, STDERR_FILENO);
  close(out);
  close(err);
  ssize_t n = pread(file, output, sizeof(output) - 1, 0);
  close(file);
  output[n] = '\0';
  return status;
}

#define PRINTS(script, text)                                                   \
  do {                                                                         \
    run(script);                                                               \
    assert_string_equal(output, text);                                         \
  } while(0)

static void words_and_quotes(void **state)
{
  (void)state;
  PRINTS("args a  b\tc # no", "[a][b][c]");
  PRINTS("args 'a b' \"c d\" ''", "[a b][c d][]");
  PRINTS("args a'b c'\"d e\"f", "[ab cd ef]");
  PRINTS("args \\$x \"\\$x \\\" \\\\ \\n\" '\\'", "[$x][$x \" \\ \\n][\\]");
  PRINTS("args a#b '#'", "[a#b][#]");
  PRINTS("args a\\ b", "[a b]");
}

static void variables(void **state)
{
  (void)state;
  PRINTS("let x 'a  b'; args $x ${x}c \"$x\" '$x' $none", "[a  b][a  bc][a  b][$x][]");
  PRINTS("let x 1; args \"{x}{none}\" \"{ x}\" \"{x\"", "[1][{ x}][{x]");
  PRINTS("let x 1; let x \"{x}2\"; args $x", "[12]");
  PRINTS("args $ a$ $1 \"${x\"", "[$][a$][$1][${x]");
  assert_int_equal(vega_setvar("", "a"), -1);

  char pid[32];
  snprintf(pid, sizeof(pid), "[%d][%d]", getpid(), getpid());
  PRINTS("args $$ \"{$}\"", pid);

  char script[8000] = "";
  for(int i = 0; i < 100; i++) /* there is no limit */
    snprintf(script + strlen(script), 40, "let v%d %d;", i, i);
  strcat(script, "args $v0 $v99");
  PRINTS(script, "[0][99]");
}

static void status(void **state)
{
  (void)state;
  PRINTS("fail; args $? ${?} \"{?}\"", "[3][3][3]");
  assert_int_equal(run("fail"), 3);
  assert_int_equal(run(""), 0);
  assert_int_equal(run("no-such-program"), 127);
  assert_string_equal(output, "no-such-program: command not found\n");
  assert_int_equal(run("sh -c 'kill -9 $$'"), 128 + 9);
  assert_int_equal(run("$none"), 0);
}

static void substitution(void **state)
{
  (void)state;
  PRINTS("args $(args a b) x$(printf 'a\\n\\n')y", "[[a][b]][xay]");
  PRINTS("args $(args $(args a))", "[[[a]]]");
  PRINTS("args $(args ')' \")\") \"$(args \"a b\")\"", "[[)][)]][[a b]]");
  PRINTS("let y 1; args $(let y 2; args $y) $y", "[[2]][1]");
  run("args $(head -c 100000 /dev/zero | tr '\\0' x)");
  assert_int_equal(strlen(output), 100002);
}

static void operators(void **state)
{
  (void)state;
  PRINTS("fail && args a || args b", "[b]");
  PRINTS("args a || args b && args c", "[a][c]");
  PRINTS("args a;;args b\n\nargs c;", "[a][b][c]");
  PRINTS("printf 'b\\na\\n' | sort | head -n 1", "a\n");
  PRINTS("args a b | cat", "[a][b]");
  assert_int_equal(run("fail | cat"), 0);
  assert_int_equal(run("cat /dev/null | fail"), 3);

  char script[400] = "args a";
  for(int i = 0; i < 30; i++)
    strcat(script, " | cat");
  PRINTS(script, "[a]");
}

static void blocks(void **state)
{
  (void)state;
  PRINTS("if args a { args b } else { args c }", "[a][b]");
  PRINTS("if fail { args b } else if fail { args c } else { args d }", "[d]");
  PRINTS("if fail && args x { args b }", "");
  PRINTS("for x in a 'b c' $none { args $x }; args $x", "[a][b c][][]");
  PRINTS("for x in a b { for y in 1 2 { args \"{x}{y}\" } }", "[a1][a2][b1][b2]");
  PRINTS("let n ''\nwhile sh -c \"test '$n' != xxx\" {\n let n x$n\n args $n\n}",
         "[x][xx][xxx]");
  PRINTS("if args a { }", "[a]");
  PRINTS("args if while fn let else in", "[if][while][fn][let][else][in]");
}

static void functions(void **state)
{
  (void)state;
  PRINTS("fn f(a b) { args $a $b }\nf 1 2; f 1; f 1 2 3", "[1][2][1][][1][2]");
  PRINTS("f x y | cat; args $(f z t)", "[x][y][[z][t]]");
  PRINTS("fn g() { fn g() { args new }; args old }\ng; g; g", "[old][new][new]");
  PRINTS("fn h() { fn i() { args i } }\nh; i; h; i", "[i][i]");
  PRINTS("fn j(x) { fail }\nj || args no", "[no]");
}

static void redirections(void **state)
{
  (void)state;
  PRINTS("let f /tmp/test_vega_$$\n"
         "args a > $f; args b >> $f; cat < $f; args c > $f; cat $f\n"
         "sh -c 'echo d' >> $f; cat $f; > $f; cat $f; rm $f",
         "[a][b][c][c]d\n");
  PRINTS("args a; args b > /dev/null; args c", "[a][c]");
  assert_int_equal(run("args a > /no/such/file"), 1);
  assert_string_equal(output, "vega: /no/such/file: No such file or directory\n");
  assert_int_equal(run("cat < /no/such/file"), 1);
  PRINTS("let x 1; cat <<< \"a $x\"", "a 1\n");
}

static void heredocs(void **state)
{
  (void)state;
  PRINTS("let x 1\ncat << END\na $x {x}\n\"b' \\$x\nEND\nargs c",
         "a 1 1\n\"b' $x\n[c]");
  PRINTS("cat << 'END'\na $x {x} \\$\nEND", "a $x {x} \\$\n");
  PRINTS("cat << A | tr a b\na\nA\nargs c", "b\n[c]");
  PRINTS("cat << A; cat << B\na\nA\nb\nB\nargs c", "a\nb\n[c]");
  PRINTS("if cat << A {\na\nA\nargs c }", "a\n[c]");
  PRINTS("cat << A\nA", "");

  static char script[150000] = "cat << END\n";
  memset(script + strlen(script), 'x', 140000); /* more than a pipe holds */
  strcat(script, "\nEND\n");
  run(script);
  assert_int_equal(strlen(output), 140001);
}

static void errors(void **state)
{
  (void)state;
  static const struct
  {
    const char *script, *message;
  } cases[] = {
      {"args a | | args b",   "vega: syntax error near '|'\n"          },
      {"args a &&\nargs b",   "vega: syntax error near 'newline'\n"    },
      {"args a }",            "vega: syntax error near '}'\n"          },
      {"args a > ; args b",   "vega: syntax error near ';'\n"          },
      {"for x of a { }",      "vega: syntax error near 'of'\n"         },
      {"if { }",              "vega: syntax error near '{'\n"          },
      {"fn f a { }",          "vega: syntax error near 'a'\n"          },
      {"let '$x' 1",          "vega: bad name: '$x'\n"                 },
      {"let x",               "vega: unexpected end of input\n"},
      {"args a & args b",     "vega: '&' (background) is not supported\n"},
  };
  for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    assert_int_equal(run(cases[i].script), 2);
    assert_string_equal(output, cases[i].message);
  }
  PRINTS("args $?", "[2]");
}

static void complete_statements(void **state)
{
  (void)state;
  static const char *const complete[] = {
      "",        "\n",           "ls\n",         "ls }\n",
      "a 'b'\n", "if a { b }\n", "a << E\nE\n",  "a <<< E\n",
      "a \\'\n", "a | | b\n",    "a \"'\" {}\n", "a # it's\n",
  };
  static const char *const incomplete[] = {
      "a 'b\n",       "a \"b\n",    "if a {\n",      "if a { b\n",
      "a << E\nb\n",  "a << E\n",   "a $(b\n",       
      "a \"$(b \")\"\n", "fn f() {\nif a { b }\n", "a << E; b << F\nE\n",
  };
  for(size_t i = 0; i < sizeof(complete) / sizeof(complete[0]); i++)
    assert_true(vega_is_complete(complete[i]));
  for(size_t i = 0; i < sizeof(incomplete) / sizeof(incomplete[0]); i++)
    assert_false(vega_is_complete(incomplete[i]));
}

static void fail_fast(void **state)
{
  (void)state;
  PRINTS("args! a; args b", "[a][b]");
  pid_t pid = fork();
  if(pid == 0) {
    close(STDERR_FILENO);
    vega_run("fail! a; args b");
    _exit(0);
  }
  int result;
  waitpid(pid, &result, 0);
  assert_int_equal(WEXITSTATUS(result), 3);
}

static int interrupting_builtin(int argc, char *const argv[])
{
  if(strcmp(argv[0], "fail") == 0)
    vega_interrupt();
  return run_builtin(argc, argv) ? 0 : 0;
}

static void interruption(void **state)
{
  (void)state;
  static const vega_host_ops_t interrupting = {is_builtin, interrupting_builtin};
  vega_init(&interrupting);
  assert_int_equal(run("while args a { fail; args b }; args c"), 130);
  assert_string_equal(output, "[a]");
  PRINTS("args d", "[d]");
  vega_init(&host);
}

static void on_interrupt(int signum)
{
  (void)signum;
  vega_interrupt();
}

/* In a session with its own terminal: run a script, type Ctrl-C once its command
 * is in the foreground, and return the status. */
static int status_after_ctrl_c(const char *script)
{
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  grantpt(master);
  unlockpt(master);
  pid_t shell = fork();
  if(shell == 0) {
    setsid();
    int tty = open(ptsname(master), O_RDWR);
    dup2(open("/dev/null", O_WRONLY), STDERR_FILENO);
    signal(SIGINT, on_interrupt);
    vega_own_terminal(tty);
    int status = vega_run(script);
    _exit(tcgetpgrp(tty) == getpgrp() ? status : 99);
  }
  pid_t group;
  do {
    usleep(1000);
    group = tcgetpgrp(master);
  } while(group <= 0 || group == shell);
  (void)write(master, "\x03", 1);
  int status;
  waitpid(shell, &status, 0);
  close(master);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

static void ctrl_c_ends_the_command_only(void **state)
{
  (void)state;
  assert_int_equal(status_after_ctrl_c("sleep 20; fail"), 130);
  assert_int_equal(status_after_ctrl_c("sleep 20 | cat"), 130);
  assert_int_equal(status_after_ctrl_c("while sleep 20 { args a }"), 130);
}

int main(void)
{
  alarm(10); /* no endless test */
  vega_init(&host);
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(words_and_quotes),
      cmocka_unit_test(variables),
      cmocka_unit_test(status),
      cmocka_unit_test(substitution),
      cmocka_unit_test(operators),
      cmocka_unit_test(blocks),
      cmocka_unit_test(functions),
      cmocka_unit_test(redirections),
      cmocka_unit_test(heredocs),
      cmocka_unit_test(errors),
      cmocka_unit_test(complete_statements),
      cmocka_unit_test(fail_fast),
      cmocka_unit_test(interruption),
      cmocka_unit_test(ctrl_c_ends_the_command_only),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
