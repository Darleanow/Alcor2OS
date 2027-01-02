/* Pipes: ring buffer, closed ends and blocking. */

#include "test_common.h"

#include <alcor2/errno.h>
#include <alcor2/fs/pipe.h>
#include <alcor2/proc/proc.h>
#include <alcor2/types.h>
#include <stdlib.h>
#include <string.h>

static int  g_wakeups;
static i64  g_wait_result;
static void (*g_other_process)(void); /* runs during the next wait */

void       *kmalloc(u64 size)
{
  return malloc(size);
}

void kfree(void *ptr)
{
  free(ptr);
}

void *kmemcpy(void *dst, const void *src, u64 n)
{
  return memcpy(dst, src, n);
}

void proc_wakeup(const void *channel)
{
  (void)channel;
  g_wakeups++;
}

void proc_io_event(void) {}

i64  proc_wait(const void *channel, u64 deadline)
{
  (void)channel;
  (void)deadline;
  if(g_other_process)
    g_other_process();
  else
    assert_true(g_wait_result < 0); /* would wait forever */
  return g_wait_result;
}

#include "../../src/kernel/sys/pipe.c"

static pipe_t *g_pipe;
static u8      g_out[3 * PIPE_BUF_SIZE];
static u8      g_in[3 * PIPE_BUF_SIZE];
static u64     g_read;

static int     setup(void **state)
{
  (void)state;
  g_wait_result   = 0;
  g_other_process = NULL;
  g_read          = 0;
  for(size_t i = 0; i < sizeof(g_out); i++)
    g_out[i] = (u8)(i * 7 + i / 256);
  g_pipe = pipe_alloc_obj();
  assert_non_null(g_pipe);
  return 0;
}

static int teardown(void **state)
{
  (void)state;
  pipe_rd_release(g_pipe);
  pipe_wr_release(g_pipe);
  assert_null(g_pipe->buffer);
  return 0;
}

static void limited_number(void **state)
{
  (void)state;
  void *others[MAX_PIPES - 1];
  for(int i = 0; i < MAX_PIPES - 1; i++)
    assert_non_null(others[i] = pipe_alloc_obj());
  assert_null(pipe_alloc_obj());
  for(int i = 0; i < MAX_PIPES - 1; i++) {
    pipe_rd_release(others[i]);
    pipe_wr_release(others[i]);
  }
}

static void keeps_the_order(void **state)
{
  (void)state;
  assert_int_equal(pipe_write_obj(g_pipe, "abc", 3), 3);
  assert_int_equal(pipe_write_obj(g_pipe, "de", 2), 2);
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 2), 2);
  assert_int_equal(pipe_read_obj(g_pipe, g_in + 2, 100), 3);
  assert_memory_equal(g_in, "abcde", 5);
}

static void wraps_around(void **state)
{
  (void)state;
  for(u64 done = 0; done < sizeof(g_out); done += 5000) {
    u64 n = sizeof(g_out) - done < 5000 ? sizeof(g_out) - done : 5000;
    assert_int_equal(pipe_write_obj(g_pipe, g_out + done, n), n);
    assert_int_equal(pipe_read_obj(g_pipe, g_in + done, n), n);
  }
  assert_memory_equal(g_in, g_out, sizeof(g_out));
}

static void poll_follows_the_content(void **state)
{
  (void)state;
  assert_false(pipe_poll_read_ready(g_pipe));
  assert_true(pipe_poll_write_ready(g_pipe));
  pipe_write_obj(g_pipe, g_out, PIPE_BUF_SIZE);
  assert_true(pipe_poll_read_ready(g_pipe));
  assert_false(pipe_poll_write_ready(g_pipe));
  assert_false(pipe_poll_read_ready(NULL));
  assert_false(pipe_poll_write_ready(NULL));
}

static void closed_writer_is_the_end(void **state)
{
  (void)state;
  pipe_write_obj(g_pipe, "x", 1);
  g_wakeups = 0;
  pipe_wr_release(g_pipe);
  assert_true(g_wakeups > 0);
  assert_int_equal(pipe_write_obj(g_pipe, "y", 1), -EBADF);
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 9), 1);
  assert_true(pipe_poll_read_ready(g_pipe));
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 9), 0);
}

static void closed_reader_is_an_error(void **state)
{
  (void)state;
  g_wakeups = 0;
  pipe_rd_release(g_pipe);
  assert_true(g_wakeups > 0);
  assert_true(pipe_poll_write_ready(g_pipe));
  assert_int_equal(pipe_write_obj(g_pipe, "y", 1), -EPIPE);
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 9), -EBADF);
}

static void write_hello(void)
{
  g_other_process = NULL;
  pipe_write_obj(g_pipe, "hello", 5);
}

static void read_waits_for_data(void **state)
{
  (void)state;
  g_other_process = write_hello;
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 9), 5);
}

static void read_some(void)
{
  i64 n = pipe_read_obj(g_pipe, g_in + g_read, 30000);
  assert_true(n > 0);
  g_read += (u64)n;
}

static void write_waits_for_space(void **state)
{
  (void)state;
  g_other_process = read_some;
  assert_int_equal(pipe_write_obj(g_pipe, g_out, sizeof(g_out)), sizeof(g_out));
  while(g_read < sizeof(g_out))
    read_some();
  assert_memory_equal(g_in, g_out, sizeof(g_out));
}

static void small_writes_are_not_split(void **state)
{
  (void)state;
  pipe_write_obj(g_pipe, g_out, PIPE_BUF_SIZE - 10);
  g_wait_result = -ERESTART;
  assert_int_equal(pipe_write_obj(g_pipe, g_out, 11), -ERESTART);
  assert_int_equal(pipe_used(g_pipe), PIPE_BUF_SIZE - 10);
  assert_int_equal(pipe_write_obj(g_pipe, g_out, PIPE_ATOMIC + 1), 10);
}

static void signals_end_the_read(void **state)
{
  (void)state;
  g_wait_result = -ERESTART;
  assert_int_equal(pipe_read_obj(g_pipe, g_in, 1), -ERESTART);
}

int main(void)
{
#define TEST(f) cmocka_unit_test_setup_teardown(f, setup, teardown)
  const struct CMUnitTest tests[] = {
      TEST(limited_number),
      TEST(keeps_the_order),
      TEST(wraps_around),
      TEST(poll_follows_the_content),
      TEST(closed_writer_is_the_end),
      TEST(closed_reader_is_an_error),
      TEST(read_waits_for_data),
      TEST(write_waits_for_space),
      TEST(small_writes_are_not_split),
      TEST(signals_end_the_read),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
