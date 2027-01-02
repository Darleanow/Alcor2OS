/**
 * @file include/alcor2/kbd.h
 * @brief Keyboard layouts and tty-line translation (scancode -> characters).
 *
 * Layout logic lives outside the PS/2 driver - similar to Linux kbd/console.
 */

#ifndef ALCOR2_KBD_H
#define ALCOR2_KBD_H

#include <alcor2/types.h>

/*
 * Linux ioctl direction/size encoding (same as _IOW et al.):
 * bits 31:30 - direction (01 = write, user -> kernel)
 * bits 23:16 - argument size in bytes
 * bits 15:8  - type character ('K' = keyboard)
 * bits  7:0  - command ordinal
 */

/**
 * ioctl(request) for stdin (fd 0): set layout by id.
 *
 * Mirrors musl `_IOW('K', 1, uint32_t)` encoding.
 *
 * Usage (user): uint32_t id = KBD_LAYOUT_FR; ioctl(0,
 * ALCOR2_IOC_KBD_SET_LAYOUT, &id);
 */
#define ALCOR2_IOC_KBD_SET_LAYOUT                                              \
  ((1U << 30) | (0x4BU << 8) | 1U | (sizeof(uint32_t) << 16))

/**
 * ioctl(request) for stdin (fd 0): toggle key-release events.
 *
 * When enabled, releasing a key sends \x00 then the bytes of the key (without
 * the modifiers), so apps can track key-up precisely. Needed for simultaneous
 * keys: PS/2 typematic only repeats the last key pressed, so without this Z+D
 * diagonal movement breaks. Mirrors musl `_IOW('K', 2, uint32_t)`.
 *
 * Usage (user): uint32_t on = 1; ioctl(0, ALCOR2_IOC_KBD_RELEASE_EVENTS, &on);
 */
#define ALCOR2_IOC_KBD_RELEASE_EVENTS                                          \
  ((1U << 30) | (0x4BU << 8) | 2U | (sizeof(uint32_t) << 16))

/** ioctl(0, ALCOR2_IOC_KBD_GET_LAYOUT, &uint32_t id): current layout. */
#define ALCOR2_IOC_KBD_GET_LAYOUT                                              \
  ((2U << 30) | (0x4BU << 8) | 3U | (sizeof(uint32_t) << 16))

/** @brief Selectable keyboard layouts. */
typedef enum
{
  KBD_LAYOUT_US = 0, /**< US QWERTY. */
  KBD_LAYOUT_FR =
      1, /**< AZERTY lettering on a US scan map; US-ASCII digit row. */
  KBD_LAYOUT_COUNT
} kbd_layout_t;

/**
 * @brief Select the active layout.
 *
 * @param layout One of ::kbd_layout_t; out-of-range falls back to US.
 */
void         kbd_set_layout(kbd_layout_t layout);
kbd_layout_t kbd_get_layout(void);

/** @brief Turn on or off the @c \\x00<char> sent when a character key goes up.
 */
void kbd_set_release_events(bool enabled);

/** @brief Handle one scancode. Called from the keyboard interrupt. */
void kbd_scancode(u8 code);

#endif /* ALCOR2_KBD_H */
