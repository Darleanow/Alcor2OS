/**
 * @file src/drivers/keyboard/keyboard.c
 * @brief PS/2 keyboard driver: one scancode per interrupt.
 */

#include <alcor2/arch/idt.h>
#include <alcor2/arch/io.h>
#include <alcor2/arch/pic.h>
#include <alcor2/drivers/keyboard.h>
#include <alcor2/kbd.h>

#define KB_DATA_PORT   0x60
#define KB_STATUS_PORT 0x64

static void keyboard_irq(u8 irq)
{
  (void)irq;
  kbd_scancode(inb(KB_DATA_PORT));
}

void keyboard_init(void)
{
  while(inb(KB_STATUS_PORT) & 0x01) /* leftovers of the firmware */
    inb(KB_DATA_PORT);
  irq_register(IRQ_KEYBOARD, keyboard_irq);
  pic_unmask(IRQ_KEYBOARD);
}
