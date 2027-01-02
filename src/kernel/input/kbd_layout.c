/**
 * @file src/kernel/input/kbd_layout.c
 * @brief PS/2 scancodes (set 1) to the bytes an xterm would send.
 *
 * Called from the keyboard interrupt. Characters are UTF-8, cursor and function
 * keys are escape sequences. The result goes to the terminal (tty.c).
 */

#include <alcor2/drivers/fb_console.h>
#include <alcor2/kbd.h>
#include <alcor2/tty.h>
#include <alcor2/types.h>

#define KEY_RELEASE   0x80 /* set in the code of a key that goes up */
#define KEY_EXTENDED  0xE0 /* comes before the code of the newer keys */
#define KEY_LCTRL     0x1D
#define KEY_LSHIFT    0x2A
#define KEY_RSHIFT    0x36
#define KEY_ALT       0x38 /* extended: right Alt */
#define KEY_CAPSLOCK  0x3A
#define KEY_PAGE_UP   0x49 /* extended */
#define KEY_PAGE_DOWN 0x51 /* extended */

/** @brief Rows that Shift + Page Up and Page Down scroll. */
#define SCROLL_ROWS 10

/* The tables hold Latin-1 characters, indexed by scancode. */
/* clang-format off */
static const u8 us_plain[128] = {
    0, 0x1b, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-',
    '=', '\b', '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p',
    '[', ']', '\n', 0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l',
    ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',',
    '.', '/', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6',
    '+', '1', '2', '3', '0', '.',
};

static const u8 us_shift[128] = {
    0, 0x1b, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_',
    '+', '\b', '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P',
    '{', '}', '\n', 0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L',
    ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<',
    '>', '?', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6',
    '+', '1', '2', '3', '0', '.',
};

static const u8 fr_plain[128] = {
    0, 0x1b, '&', 0xe9, '"', '\'', '(', '-', 0xe8, '_', 0xe7, 0xe0, ')',
    '=', '\b', '\t', 'a', 'z', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p',
    '^', '$', '\n', 0, 'q', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l',
    'm', 0xf9, '*', 0, '\\', 'w', 'x', 'c', 'v', 'b', 'n', ',', ';',
    ':', '!', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6',
    '+', '1', '2', '3', '0', '.', 0, 0, '<',
};

static const u8 fr_shift[128] = {
    0, 0x1b, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xb0,
    '+', '\b', '\t', 'A', 'Z', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P',
    0xa8, 0xa3, '\n', 0, 'Q', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L',
    'M', '%', 0xb5, 0, '|', 'W', 'X', 'C', 'V', 'B', 'N', '?', '.',
    '/', 0xa7, 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, '7', '8', '9', '-', '4', '5', '6',
    '+', '1', '2', '3', '0', '.', 0, 0, '>',
};

static const u8 fr_alt[128] = {
    [0x03] = '~', [0x04] = '#', [0x05] = '{',  [0x06] = '[',
    [0x07] = '|', [0x08] = '`', [0x09] = '\\', [0x0a] = '^',
    [0x0b] = '@', [0x0c] = ']', [0x0d] = '}',  [0x1b] = 0xa4,
};
/* clang-format on */

static const struct
{
  const u8 *plain;
  const u8 *shift;
  const u8 *alt;
} layouts[KBD_LAYOUT_COUNT] = {
    [KBD_LAYOUT_US] = {us_plain, us_shift, NULL  },
    [KBD_LAYOUT_FR] = {fr_plain, fr_shift, fr_alt},
};

/** @brief Escape sequence of a key, as in the terminfo of xterm. */
typedef struct
{
  enum
  {
    SEQ_NONE,
    SEQ_CURSOR, /**< @c ESC@c O or @c ESC@c [, as the program asked (DECCKM). */
    SEQ_SS3,    /**< @c ESC@c O then @c value. */
    SEQ_TILDE   /**< @c ESC@c [, @c value in decimal and @c ~. */
  } kind;
  u8 value;
} key_sequence_t;

static const key_sequence_t function_keys[128] = {
    [0x3b] = {SEQ_SS3,   'P'}, /* F1 */
    [0x3c] = {SEQ_SS3,   'Q'},
      [0x3d] = {SEQ_SS3,   'R'},
    [0x3e] = {SEQ_SS3,   'S'},
      [0x3f] = {SEQ_TILDE, 15 }, /* F5 */
    [0x40] = {SEQ_TILDE, 17 },
      [0x41] = {SEQ_TILDE, 18 },
    [0x42] = {SEQ_TILDE, 19 },
      [0x43] = {SEQ_TILDE, 20 },
    [0x44] = {SEQ_TILDE, 21 }, /* F10 */
    [0x57] = {SEQ_TILDE, 23 },
      [0x58] = {SEQ_TILDE, 24 },
};

static const key_sequence_t extended_keys[128] = {
    [0x48] = {SEQ_CURSOR, 'A'}, /* up, down, right, left */
    [0x50] = {SEQ_CURSOR, 'B'},
    [0x4d] = {SEQ_CURSOR, 'C'},
    [0x4b] = {SEQ_CURSOR, 'D'},
    [0x47] = {SEQ_SS3,    'H'}, /* Home, End */
    [0x4f] = {SEQ_SS3,    'F'},
    [0x52] = {SEQ_TILDE,  2  }, /* Insert, Delete */
    [0x53] = {SEQ_TILDE,  3  },
    [0x49] = {SEQ_TILDE,  5  }, /* Page Up, Page Down */
    [0x51] = {SEQ_TILDE,  6  },
};

static struct
{
  bool extended; /**< The last code was @ref KEY_EXTENDED. */
  bool shift;
  bool ctrl;
  bool left_alt;
  bool right_alt;
  bool capslock;
} keys;

static kbd_layout_t current_layout = KBD_LAYOUT_US;
static bool         release_events = false;

void                kbd_set_layout(kbd_layout_t layout)
{
  current_layout = (unsigned)layout < KBD_LAYOUT_COUNT ? layout : KBD_LAYOUT_US;
}

kbd_layout_t kbd_get_layout(void)
{
  return current_layout;
}

void kbd_set_release_events(bool enabled)
{
  release_events = enabled;
}

static void send_sequence(const key_sequence_t *seq, bool released)
{
  if(seq->kind == SEQ_NONE || (released && !release_events))
    return;
  if(released)
    tty_input(0);
  bool ss3 = seq->kind == SEQ_SS3 ||
             (seq->kind == SEQ_CURSOR && fb_console_app_cursor_keys());
  tty_input(0x1b);
  tty_input(ss3 ? 'O' : '[');
  if(seq->kind != SEQ_TILDE) {
    tty_input(seq->value);
    return;
  }
  if(seq->value >= 10)
    tty_input((u8)('0' + seq->value / 10));
  tty_input((u8)('0' + seq->value % 10));
  tty_input('~');
}

static void extended_key(u8 key, bool released)
{
  if(key == KEY_ALT)
    keys.right_alt = !released;
  else if(!released && keys.shift && key == KEY_PAGE_UP)
    fb_console_scrollback_up(SCROLL_ROWS);
  else if(!released && keys.shift && key == KEY_PAGE_DOWN)
    fb_console_scrollback_down(SCROLL_ROWS);
  else
    send_sequence(&extended_keys[key], released);
}

/** @brief Track a modifier key. @return @c false if @p key is not one. */
static bool modifier_key(u8 key, bool released)
{
  switch(key) {
  case KEY_LSHIFT:
  case KEY_RSHIFT:
    keys.shift = !released;
    return true;
  case KEY_LCTRL:
    keys.ctrl = !released;
    return true;
  case KEY_ALT:
    keys.left_alt = !released;
    return true;
  case KEY_CAPSLOCK:
    if(!released)
      keys.capslock = !keys.capslock;
    return true;
  default:
    return false;
  }
}

static bool is_letter(u8 c)
{
  return c >= 'a' && c <= 'z';
}

static void character_key(u8 key)
{
  const u8 *plain = layouts[current_layout].plain;
  const u8 *alt   = layouts[current_layout].alt;
  u8        c     = plain[key];

  if(keys.ctrl) {
    if(is_letter(c))
      tty_input((u8)(c - 'a' + 1));
    return;
  }
  if(alt && (keys.left_alt || keys.right_alt) && alt[key])
    c = alt[key];
  else if(keys.shift != (keys.capslock && is_letter(c)))
    c = layouts[current_layout].shift[key];

  if(c >= 0x80) {
    tty_input((u8)(0xC0 | (c >> 6)));
    c = 0x80 | (c & 0x3F);
  }
  if(c)
    tty_input(c);
}

void kbd_scancode(u8 code)
{
  if(code == KEY_EXTENDED) {
    keys.extended = true;
    return;
  }
  bool extended = keys.extended;
  bool released = (code & KEY_RELEASE) != 0;
  u8   key      = code & (u8)~KEY_RELEASE;
  keys.extended = false;

  if(extended) {
    extended_key(key, released);
  } else if(modifier_key(key, released)) {
    return;
  } else if(function_keys[key].kind != SEQ_NONE) {
    send_sequence(&function_keys[key], released);
  } else if(released) {
    u8 c = layouts[current_layout].plain[key];
    if(release_events && c) {
      tty_input(0);
      tty_input(c);
    }
  } else {
    character_key(key);
  }
}
