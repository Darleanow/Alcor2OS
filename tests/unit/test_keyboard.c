/* Keyboard driver: every interrupt forwards one scancode. */

#include "test_common.h"

#define ALCOR2_IO_H
#include <alcor2/types.h>

/* The controller reports one byte less at every read of the data port */
static u8  g_scancode;
static int g_pending;

static u8  inb(u16 port)
{
  if(port == 0x64)
    return g_pending > 0;
  g_pending--;
  return g_scancode;
}

static int g_unmasked = -1;
void       pic_unmask(u8 irq)
{
  g_unmasked = irq;
}

static void (*g_handler)(u8);
void        irq_register(u8 irq, void (*handler)(u8))
{
  (void)irq;
  g_handler = handler;
}

static int g_received = -1;
void       kbd_scancode(u8 code)
{
  g_received = code;
}

#include "../../src/drivers/keyboard/keyboard.c"

static void init_drains_and_forwards(void **state)
{
  (void)state;
  g_pending = 3;
  keyboard_init();
  assert_int_equal(g_pending, 0);
  assert_int_equal(g_received, -1);
  assert_int_equal(g_unmasked, IRQ_KEYBOARD);
  g_scancode = 0x1e;
  g_handler(IRQ_KEYBOARD);
  assert_int_equal(g_received, 0x1e);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(init_drains_and_forwards),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
