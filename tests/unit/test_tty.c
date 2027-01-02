/* Line editing, raw reads and interrupt keys of the terminal. */

#include "test_common.h"
#include "user_mocks.h"

#include <alcor2/errno.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>
#include <alcor2/tty.h>
#include <alcor2/types.h>
#include <string.h>

static proc_t      g_proc;
static int         g_signal;
static u64         g_signalled_group;
static char        g_echo[64];
static u64         g_now;
static const char *g_typed_later; /* arrives during the next wait */
static i64         g_wait_result;

void               cpu_disable_interrupts(void) {}
void               cpu_enable_interrupts(void) {}

u64                pit_get_ns(void)
{
  return g_now;
}

void fb_console_write(const void *buf, size_t len)
{
  strncat(g_echo, buf, len);
}

bool vmm_is_user_range(const void *p, u64 n)
{
  (void)p;
  (void)n;
  return true;
}

proc_t *proc_current(void)
{
  return &g_proc;
}

i64 proc_signal_group(u64 pgid, int signum)
{
  g_signalled_group = pgid;
  g_signal          = signum;
  return 0;
}

u64 proc_group_session(u64 pgid)
{
  return pgid == 7 ? INIT_PID : pgid == 8 ? 8 : 0;
}

void proc_io_event(void) {}

u32  proc_io_events(void)
{
  return 0;
}

static void type(const char *s)
{
  while(*s)
    tty_input((u8)*s++);
}

i64 proc_wait_io(u32 seen, u64 deadline)
{
  (void)seen;
  if(g_typed_later) {
    type(g_typed_later);
    g_typed_later = NULL;
    return 0;
  }
  assert_true(deadline || g_wait_result < 0); /* would wait forever */
  if(g_wait_result == 0) {
    g_now = deadline;
    return -ETIMEDOUT;
  }
  return g_wait_result;
}

#include "../../src/kernel/input/tty.c"

static int setup(void **state)
{
  (void)state;
  char drain[16];
  termios.c_lflag = 0;
  while(tty_readable())
    tty_read(drain, sizeof(drain));
  tty_init();
  foreground    = INIT_PID;
  g_proc.sid    = INIT_PID;
  g_signal      = 0;
  g_echo[0]     = '\0';
  g_typed_later = NULL;
  g_wait_result = 0;
  return 0;
}

static void expect_read(u64 count, const char *expected)
{
  char buf[64] = {0};
  i64  len     = tty_read(buf, count);
  assert_int_equal(len, strlen(expected));
  assert_memory_equal(buf, expected, (size_t)len);
}

static void raw_mode(u8 min, u8 time)
{
  termios.c_lflag           = 0;
  termios.c_cc[KTERM_VMIN]  = min;
  termios.c_cc[KTERM_VTIME] = time;
}

static void a_line_is_read_once_complete(void **state)
{
  (void)state;
  type("hel");
  assert_false(tty_readable());
  g_typed_later = "lo\n";
  expect_read(63, "hello\n");
  assert_string_equal(g_echo, "hello\r\n");
  assert_false(tty_readable());
}

static void short_reads_keep_the_rest(void **state)
{
  (void)state;
  type("hello\nnext\n");
  assert_true(tty_readable());
  expect_read(2, "he");
  expect_read(63, "llo\n");
  expect_read(63, "next\n");
}

static void editing_keys(void **state)
{
  (void)state;
  type("ab\x7f\bc\n");
  expect_read(63, "c\n");
  type("x\xc3\xa9\x7f\n"); /* one backspace for two bytes */
  expect_read(63, "x\n");
  type("nothing left\x15ok\n");
  expect_read(63, "ok\n");
  type("\x7f\n");
  expect_read(63, "\n");
}

static void ctrl_d(void **state)
{
  (void)state;
  type("\x04");
  assert_true(tty_readable());
  expect_read(63, "");
  assert_false(tty_readable());
  type("partial\x04");
  expect_read(63, "partial");
}

static void long_lines_are_cut(void **state)
{
  (void)state;
  char buf[LINE_SIZE + 10];
  termios.c_lflag &= ~KTERM_ECHO;
  for(int i = 0; i < 500; i++)
    type("z");
  type("\n");
  assert_int_equal(tty_read(buf, sizeof(buf)), LINE_SIZE);
  assert_int_equal(buf[LINE_SIZE - 1], '\n');
}

static void ctrl_c_drops_the_input(void **state)
{
  (void)state;
  type("unwanted\x03new\n");
  expect_read(63, "new\n");
  raw_mode(1, 0); /* no ISIG: an ordinary byte */
  type("\x03");
  expect_read(63, "\x03");
}

static void raw_reads_what_is_there(void **state)
{
  (void)state;
  raw_mode(1, 0);
  type("abc");
  expect_read(63, "abc");
  g_typed_later = "d";
  expect_read(63, "d");
  assert_string_equal(g_echo, "");
}

static void raw_without_waiting(void **state)
{
  (void)state;
  raw_mode(0, 0);
  expect_read(63, "");
  type("x");
  expect_read(63, "x");
}

static void raw_with_a_time_limit(void **state)
{
  (void)state;
  raw_mode(0, 2);
  u64 start = g_now;
  expect_read(63, "");
  assert_int_equal(g_now - start, 2 * VTIME_NS);
  raw_mode(3, 1); /* the limit starts at the first byte */
  g_typed_later = "a";
  expect_read(63, "a");
}

static void signals_end_the_read(void **state)
{
  (void)state;
  char buf[4];
  g_wait_result = -ERESTART;
  assert_int_equal(tty_read(buf, 4), -ERESTART);
  raw_mode(4, 0);
  assert_int_equal(tty_read(buf, 4), -ERESTART);
  type("a");
  expect_read(4, "a");
}

static void full_queue_drops_bytes(void **state)
{
  (void)state;
  raw_mode(1, 0);
  for(int i = 0; i < INPUT_SIZE + 5; i++)
    tty_input('q');
  char buf[INPUT_SIZE + 5];
  assert_int_equal(tty_read(buf, sizeof(buf)), INPUT_SIZE);
}

static void interrupt_keys_reach_the_foreground(void **state)
{
  (void)state;
  u32 pgid = 7;
  assert_int_equal(tty_ioctl(KTERM_TIOCSPGRP, (u64)&pgid), 0);
  type("a");
  assert_int_equal(g_signal, 0);
  type("\x03");
  assert_int_equal(g_signal, SIGINT);
  assert_int_equal(g_signalled_group, 7);
  type("\x1c");
  assert_int_equal(g_signal, SIGQUIT);
  tty_input(0);
  raw_mode(1, 0);
  g_signal = 0;
  type("\x03");
  assert_int_equal(g_signal, 0);
}

static void only_a_group_of_the_session_gets_the_terminal(void **state)
{
  (void)state;
  u32 pgid = 8; /* another session */
  assert_int_equal(tty_ioctl(KTERM_TIOCSPGRP, (u64)&pgid), -EPERM);
  pgid = 9; /* no such group */
  assert_int_equal(tty_ioctl(KTERM_TIOCSPGRP, (u64)&pgid), -EPERM);
  assert_int_equal(tty_ioctl(KTERM_TIOCGPGRP, (u64)&pgid), 0);
  assert_int_equal(pgid, INIT_PID);
  g_proc.sid = 8;
  assert_int_equal(tty_ioctl(KTERM_TIOCGPGRP, (u64)&pgid), -ENOTTY);
  pgid = 7;
  assert_int_equal(tty_ioctl(KTERM_TIOCSPGRP, (u64)&pgid), -ENOTTY);
}

static void ctrl_c_drops_the_edited_line(void **state)
{
  (void)state;
  type("half");
  assert_false(tty_readable()); /* now in the line, not in the queue */
  type("\x03new\n");
  expect_read(63, "new\n");
  type("full\n");
  assert_true(tty_readable());
  type("\x03");
  assert_false(tty_readable());
}

static void raw_mode_gets_the_rest_of_the_line(void **state)
{
  (void)state;
  type("hello\nnext");
  expect_read(2, "he");
  raw_mode(1, 0);
  assert_true(tty_readable());
  expect_read(63, "llo\nnext");
  assert_false(tty_readable());
}

static void settings(void **state)
{
  (void)state;
  k_termios_t t = {0};
  assert_int_equal(tty_ioctl(KTERM_TCGETS, (u64)&t), 0);
  assert_true(t.c_lflag & KTERM_ICANON);
  t.c_lflag &= ~KTERM_ICANON;
  type("kept");
  assert_int_equal(tty_ioctl(KTERM_TCSETS, (u64)&t), 0);
  expect_read(63, "kept");
  type("flushed");
  assert_int_equal(tty_ioctl(KTERM_TCSETSF, (u64)&t), 0);
  assert_false(tty_readable());
  assert_int_equal(tty_ioctl(0x1234, 0), -ENOTTY);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(a_line_is_read_once_complete, setup),
      cmocka_unit_test_setup(short_reads_keep_the_rest, setup),
      cmocka_unit_test_setup(editing_keys, setup),
      cmocka_unit_test_setup(ctrl_d, setup),
      cmocka_unit_test_setup(long_lines_are_cut, setup),
      cmocka_unit_test_setup(ctrl_c_drops_the_input, setup),
      cmocka_unit_test_setup(raw_reads_what_is_there, setup),
      cmocka_unit_test_setup(raw_without_waiting, setup),
      cmocka_unit_test_setup(raw_with_a_time_limit, setup),
      cmocka_unit_test_setup(signals_end_the_read, setup),
      cmocka_unit_test_setup(full_queue_drops_bytes, setup),
      cmocka_unit_test_setup(interrupt_keys_reach_the_foreground, setup),
      cmocka_unit_test_setup(only_a_group_of_the_session_gets_the_terminal, setup),
      cmocka_unit_test_setup(ctrl_c_drops_the_edited_line, setup),
      cmocka_unit_test_setup(raw_mode_gets_the_rest_of_the_line, setup),
      cmocka_unit_test_setup(settings, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
