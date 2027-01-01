/* Unit tests for src/drivers/keyboard/keyboard.c */

#include "test_common.h"

#define ALCOR2_IO_H
#include <alcor2/types.h>

/* The controller reports one byte less at every read of the data port */
static u8  g_scancode = 0;
static int g_pending  = 0;

static u8  inb(u16 port)
{
  if(port == 0x64)
    return g_pending > 0;
  g_pending--;
  return g_scancode;
}

void       cpu_disable_interrupts(void) {}
void       cpu_enable_interrupts(void) {}

static int g_unmasked = -1;
void       pic_unmask(u8 irq)
{
  g_unmasked = irq;
}

static void (*g_handler)(u8) = NULL;
void        irq_register(u8 irq, void (*handler)(u8))
{
  (void)irq;
  g_handler = handler;
}

#include "../../src/drivers/keyboard/keyboard.c"

static int reset(void **state)
{
  (void)state;
  kb_read_pos   = 0;
  kb_write_pos  = 0;
  kb_drop_count = 0;
  g_pending     = 0;
  g_unmasked    = -1;
  g_handler     = NULL;
  return 0;
}

/* kb_push / keyboard_raw_available / keyboard_raw_pop */

static void empty_buffer_not_available(void **state)
{
  (void)state;
  assert_false(keyboard_raw_available());
}

static void push_makes_data_available(void **state)
{
  (void)state;
  kb_push(0x1C);
  assert_true(keyboard_raw_available());
}

static void pop_returns_pushed_byte(void **state)
{
  (void)state;
  kb_push(0x42);
  assert_int_equal(keyboard_raw_pop(), 0x42);
  assert_false(keyboard_raw_available());
}

static void fifo_order_preserved(void **state)
{
  (void)state;
  kb_push(1);
  kb_push(2);
  kb_push(3);
  assert_int_equal(keyboard_raw_pop(), 1);
  assert_int_equal(keyboard_raw_pop(), 2);
  assert_int_equal(keyboard_raw_pop(), 3);
}

static void buffer_wraps_around(void **state)
{
  (void)state;
  /* Fill all but one slot (capacity = KB_BUFFER_SIZE - 1). */
  for(int i = 0; i < KB_BUFFER_SIZE - 1; i++)
    kb_push((u8)i);
  /* Drain first half, then push more to force wraparound. */
  for(int i = 0; i < 10; i++)
    keyboard_raw_pop();
  for(int i = 0; i < 10; i++)
    kb_push((u8)(0xA0 + i));
  /* Remaining original bytes are still in order. */
  assert_int_equal(keyboard_raw_pop(), 10);
}

static void full_buffer_drops_and_counts(void **state)
{
  (void)state;
  /* Fill to capacity. */
  for(int i = 0; i < KB_BUFFER_SIZE - 1; i++)
    kb_push(0xAA);
  assert_int_equal(kb_drop_count, 0);
  /* One more push must drop. */
  kb_push(0xBB);
  assert_int_equal(kb_drop_count, 1);
  /* Buffer still holds original data. */
  assert_int_equal(keyboard_raw_pop(), 0xAA);
}

/* keyboard_raw_peek */

static void peek_null_dst_returns_zero(void **state)
{
  (void)state;
  kb_push(0x10);
  assert_int_equal(keyboard_raw_peek(NULL, 8), 0);
}

static void peek_cap_zero_returns_zero(void **state)
{
  (void)state;
  u8 buf[4] = {0};
  kb_push(0x10);
  assert_int_equal(keyboard_raw_peek(buf, 0), 0);
}

static void peek_copies_without_consuming(void **state)
{
  (void)state;
  kb_push(0x01);
  kb_push(0x02);
  u8 buf[4] = {0};
  assert_int_equal(keyboard_raw_peek(buf, 4), 2);
  assert_int_equal(buf[0], 0x01);
  assert_int_equal(buf[1], 0x02);
  assert_true(keyboard_raw_available());
}

static void peek_respects_cap(void **state)
{
  (void)state;
  kb_push(0x0A);
  kb_push(0x0B);
  kb_push(0x0C);
  u8 buf[2] = {0};
  assert_int_equal(keyboard_raw_peek(buf, 2), 2);
  assert_int_equal(buf[0], 0x0A);
  assert_int_equal(buf[1], 0x0B);
}

static void drop_count_accessible(void **state)
{
  (void)state;
  assert_int_equal(keyboard_raw_drop_count(), 0);
  for(int i = 0; i < KB_BUFFER_SIZE - 1; i++)
    kb_push(0xAA);
  kb_push(0xBB);
  kb_push(0xCC);
  assert_int_equal(keyboard_raw_drop_count(), 2);
}

static void capacity_is_buffer_size_minus_one(void **state)
{
  (void)state;
  /* Ring buffer uses one slot as sentinel: capacity = KB_BUFFER_SIZE - 1. */
  for(int i = 0; i < KB_BUFFER_SIZE - 1; i++)
    kb_push((u8)i);
  assert_int_equal(kb_drop_count, 0);
  kb_push(0xFF);
  assert_int_equal(kb_drop_count, 1);
}

static void pop_on_empty_buffer_does_not_advance_past_write(void **state)
{
  (void)state;
  /* Buffer is empty: pop must not move read_pos past write_pos.
   * If it does, the next available() check would spuriously return true. */
  assert_false(keyboard_raw_available());
  keyboard_raw_pop(); /* UB in current impl - read_pos wraps past write_pos */
  assert_false(keyboard_raw_available());
}

static void multiple_drops_accumulate(void **state)
{
  (void)state;
  for(int i = 0; i < KB_BUFFER_SIZE - 1; i++)
    kb_push(0xAA);
  for(int i = 0; i < 5; i++)
    kb_push(0xFF);
  assert_int_equal(kb_drop_count, 5);
}

static void keyboard_irq_pushes_scancode(void **state)
{
  (void)state;
  g_scancode = 0x1E;
  keyboard_irq();
  assert_true(keyboard_raw_available());
  assert_int_equal(keyboard_raw_pop(), 0x1E);
}

/* Stale bytes are dropped, then the handler is live */
static void keyboard_init_registers_irq(void **state)
{
  (void)state;
  g_pending = 3;
  keyboard_init();
  assert_int_equal(g_pending, 0);
  assert_int_equal(g_unmasked, IRQ_KEYBOARD);
  assert_false(keyboard_raw_available());

  g_scancode = 0x1C;
  g_handler(IRQ_KEYBOARD);
  assert_int_equal(keyboard_raw_pop(), 0x1C);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(empty_buffer_not_available, reset),
      cmocka_unit_test_setup(push_makes_data_available, reset),
      cmocka_unit_test_setup(pop_returns_pushed_byte, reset),
      cmocka_unit_test_setup(fifo_order_preserved, reset),
      cmocka_unit_test_setup(buffer_wraps_around, reset),
      cmocka_unit_test_setup(full_buffer_drops_and_counts, reset),
      cmocka_unit_test_setup(peek_null_dst_returns_zero, reset),
      cmocka_unit_test_setup(peek_cap_zero_returns_zero, reset),
      cmocka_unit_test_setup(peek_copies_without_consuming, reset),
      cmocka_unit_test_setup(peek_respects_cap, reset),
      cmocka_unit_test_setup(drop_count_accessible, reset),
      cmocka_unit_test_setup(capacity_is_buffer_size_minus_one, reset),
      cmocka_unit_test_setup(
          pop_on_empty_buffer_does_not_advance_past_write, reset
      ),
      cmocka_unit_test_setup(multiple_drops_accumulate, reset),
      cmocka_unit_test_setup(keyboard_irq_pushes_scancode, reset),
      cmocka_unit_test_setup(keyboard_init_registers_irq, reset),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
