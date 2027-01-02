#include "test_common.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/types.h>

/* The shell fails to start, then ends, then the test stops the loop. */
static int         g_forks;
static int         g_waits;
static int         g_sleeps;
static jmp_buf     g_end;
static const int   g_waited[] = {-1, 50, 7};
static const char *g_executed;
static bool        g_is_child;

pid_t              fork(void)
{
  if(g_is_child)
    return 0;
  if(g_forks == 2)
    longjmp(g_end, 1);
  return g_forks++ == 0 ? -1 : 7;
}

pid_t wait(int *status)
{
  *status = 0;
  return g_waited[g_waits++];
}

unsigned sleep(unsigned)
{
  g_sleeps++;
  return 0;
}

int execl(const char *path, const char *, ...)
{
  g_executed = path;
  return -1;
}

void _exit(int status)
{
  longjmp(g_end, status);
}

void perror(const char *) {}

#define main init_main
#include "../../user/init/main.c"
#undef main

static void restarts_the_shell_and_reaps_the_others(void **)
{
  if(setjmp(g_end) == 0)
    init_main();
  assert_int_equal(g_forks, 2);
  assert_int_equal(g_waits, 3);
  assert_int_equal(g_sleeps, 1); /* only after the failure */
}

static void child_ends_without_a_shell(void **)
{
  g_is_child = true;
  int status = setjmp(g_end);
  if(status == 0)
    init_main();
  assert_int_equal(status, 127);
  assert_string_equal(g_executed, "/init/shell");
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(restarts_the_shell_and_reaps_the_others),
      cmocka_unit_test(child_ends_without_a_shell),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
