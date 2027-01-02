/* Scancodes in, terminal bytes out. */

#include "test_common.h"

#include <alcor2/kbd.h>
#include <alcor2/tty.h>
#include <alcor2/types.h>
#include <string.h>

static char g_sent[64];
static int  g_len;
static bool g_app_cursor;
static int  g_scrolled;

void        tty_input(u8 byte)
{
  g_sent[g_len++] = (char)byte;
}

bool fb_console_app_cursor_keys(void)
{
  return g_app_cursor;
}

void fb_console_scrollback_up(int lines)
{
  g_scrolled += lines;
}

void fb_console_scrollback_down(int lines)
{
  g_scrolled -= lines;
}

#include "../../src/kernel/input/kbd_layout.c"

static int setup(void **state)
{
  (void)state;
  memset(&keys, 0, sizeof(keys));
  g_app_cursor = false;
  g_scrolled   = 0;
  kbd_set_layout(KBD_LAYOUT_US);
  kbd_set_release_events(false);
  return 0;
}

/* Press the keys of a string of scancodes, and check what comes out. */
#define EXPECT(codes, text) expect(codes, sizeof(codes) - 1, text, sizeof(text) - 1)

static void expect(const char *codes, int count, const char *text, int len)
{
  g_len = 0;
  for(int i = 0; i < count; i++)
    kbd_scancode((u8)codes[i]);
  assert_int_equal(g_len, len);
  assert_memory_equal(g_sent, text, (size_t)len);
}

static void us_characters(void **state)
{
  (void)state;
  EXPECT("\x1e\x9e", "a"); /* down then up */
  EXPECT("\x2a\x1e\x02\xaa\x1e", "A!a");
  EXPECT("\x36\x1e\xb6", "A");
  EXPECT("\x1c\x0e\x0f\x39\x01", "\n\b\t \x1b");
}

static void fr_characters(void **state)
{
  (void)state;
  kbd_set_layout(KBD_LAYOUT_FR);
  EXPECT("\x10\x11\x1e\x27", "azqm");
  EXPECT("\x02\x2a\x02\xaa", "&1");
  EXPECT("\x03\x08\x28", "\xc3\xa9\xc3\xa8\xc3\xb9"); /* e acute, e grave, u grave */
  EXPECT("\x56\x2a\x56\xaa", "<>");
  EXPECT("\xe0\x38\x0b\x05\xe0\xb8\x0b", "@{\xc3\xa0"); /* right Alt */
  EXPECT("\x38\x06\xb8", "[");                          /* left Alt */
}

static void caps_lock_only_changes_letters(void **state)
{
  (void)state;
  EXPECT("\x3a\xba\x1e\x02", "A1");
  EXPECT("\x2a\x1e\x02\xaa", "a!");
  EXPECT("\x3a\xba\x1e", "a");
}

static void unknown_layout_is_us(void **state)
{
  (void)state;
  kbd_set_layout((kbd_layout_t)42);
  EXPECT("\x10", "q");
}

static void ctrl_letters(void **state)
{
  (void)state;
  EXPECT("\x1d\x2e\x9d\x2e", "\x03"
                             "c");
  EXPECT("\x1d\x02\x9d", "");
  kbd_set_layout(KBD_LAYOUT_FR);
  EXPECT("\x1d\x10\x9d", "\x01"); /* follows the layout */
}

static void cursor_keys_follow_the_mode(void **state)
{
  (void)state;
  EXPECT("\xe0\x48\xe0\xc8", "\033[A");
  EXPECT("\xe0\x50\xe0\x4d\xe0\x4b", "\033[B\033[C\033[D");
  g_app_cursor = true;
  EXPECT("\xe0\x48", "\033OA");
}

static void other_sequences(void **state)
{
  (void)state;
  EXPECT("\xe0\x47\xe0\x4f", "\033OH\033OF");
  EXPECT("\xe0\x52\xe0\x53\xe0\x49\xe0\x51", "\033[2~\033[3~\033[5~\033[6~");
  EXPECT("\x3b\x3c\x3d\x3e", "\033OP\033OQ\033OR\033OS");
  EXPECT("\x3f\x40\x44\x57\x58", "\033[15~\033[17~\033[21~\033[23~\033[24~");
}

static void shift_page_scrolls(void **state)
{
  (void)state;
  EXPECT("\x2a\xe0\x49\xe0\xc9\xe0\x49", "");
  assert_int_equal(g_scrolled, 2 * SCROLL_ROWS);
  EXPECT("\xe0\x51\xaa", "");
  assert_int_equal(g_scrolled, SCROLL_ROWS);
}

static void release_events_send_the_plain_character(void **state)
{
  (void)state;
  kbd_set_release_events(true);
  EXPECT("\x2a\x1e\x9e\xaa", "A\0a");
}

static void release_events_send_the_sequences(void **state)
{
  (void)state;
  EXPECT("\xe0\xcb\xbb", "");
  kbd_set_release_events(true);
  EXPECT("\xe0\x4b\xe0\xcb", "\x1b[D\0\x1b[D"); /* left */
  EXPECT("\x3b\xbb", "\x1bOP\0\x1bOP");          /* F1 */
  EXPECT("\xe0\x38\xe0\xb8", "");                /* right Alt */
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(us_characters, setup),
      cmocka_unit_test_setup(fr_characters, setup),
      cmocka_unit_test_setup(caps_lock_only_changes_letters, setup),
      cmocka_unit_test_setup(unknown_layout_is_us, setup),
      cmocka_unit_test_setup(ctrl_letters, setup),
      cmocka_unit_test_setup(cursor_keys_follow_the_mode, setup),
      cmocka_unit_test_setup(other_sequences, setup),
      cmocka_unit_test_setup(shift_page_scrolls, setup),
      cmocka_unit_test_setup(release_events_send_the_plain_character, setup),
      cmocka_unit_test_setup(release_events_send_the_sequences, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
