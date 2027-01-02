/* Escape sequences seen from the cell grid: parser, cursor and scrolling. */

#include "test_common.h"

#include <alcor2/types.h>
#include <stdlib.h>
#include <string.h>

#include <kernel/drivers/fb_console/internal.h>

#define COLS 10
#define ROWS 5

fb_console_ctx_t fb_ctx;

void             *kmalloc(u64 size)
{
  return malloc(size);
}

void kfree(void *ptr)
{
  free(ptr);
}

void blit_cell_data(const fb_cell_t *c, int col, int row)
{
  (void)c;
  assert_in_range(col, 0, COLS - 1);
  assert_in_range(row, 0, ROWS - 1);
}

void blit_cell(int col, int row)
{
  blit_cell_data(NULL, col, row);
}

void caret_erase(void) {}
void caret_clear_drawn(void) {}
void mouse_cursor_invalidate_for_scroll(void) {}

static void print(const char *s)
{
  while(*s)
    feed_byte((u8)*s++);
}

static void assert_rows(const char *const expected[ROWS])
{
  for(int row = 0; row < ROWS; row++) {
    char text[COLS + 1];
    for(int col = 0; col < COLS; col++)
      text[col] = (char)cell_at(col, row)->cp;
    int len = COLS;
    while(len > 0 && text[len - 1] == ' ')
      len--;
    text[len] = '\0';
    assert_string_equal(text, expected[row]);
  }
}

static int setup(void **state)
{
  static fb_cell_t cells[ROWS * COLS];
  (void)state;
  memset(&fb_ctx, 0, sizeof(fb_ctx));
  for(int i = 0; i < ROWS * COLS; i++)
    cells[i] = (fb_cell_t) {.cp = ' '};
  fb_ctx.cells      = cells;
  fb_ctx.cols       = COLS;
  fb_ctx.rows       = ROWS;
  fb_ctx.scroll_bot = ROWS - 1;
  return 0;
}

static void huge_parameters_keep_the_cursor_inside(void **state)
{
  (void)state;
  const char *const finals = "ABCDGHdfJKLMPXrsu";
  for(const char *f = finals; *f; f++) {
    char sequence[] = "\033[4294967295;2147483649?X";
    sequence[sizeof(sequence) - 2] = *f;
    setup(NULL);
    print("a\n");
    print(sequence);
    assert_in_range(fb_ctx.cx, 0, COLS);
    assert_in_range(fb_ctx.cy, 0, ROWS - 1);
    print("b");
  }
}

static void repeat_is_bounded(void **state)
{
  (void)state;
  print("x\033[4294967295b");
  assert_int_equal(cell_at(0, 0)->cp, 'x');
}

static void wraps_and_scrolls(void **state)
{
  (void)state;
  print("0123456789ab\n1\n2\n3\n4");
  assert_rows((const char *const[]) {"ab", "1", "2", "3", "4"});
}

static void line_feed_stays_in_the_region(void **state)
{
  (void)state;
  print("top\n1\n2\n3\nend\033[2;4r\033[4;1H\nnew");
  assert_rows((const char *const[]) {"top", "2", "3", "new", "end"});
}

static void reverse_line_feed_stays_in_the_region(void **state)
{
  (void)state;
  print("top\n1\n2\n3\nend\033[2;4r\033[2;1H\033Mnew");
  assert_rows((const char *const[]) {"top", "new", "1", "2", "end"});
}

static void insert_and_delete_lines(void **state)
{
  (void)state;
  print("0\n1\n2\n3\n4\033[2;1H\033[2L");
  assert_rows((const char *const[]) {"0", "", "", "1", "2"});
  print("\033[3M");
  assert_rows((const char *const[]) {"0", "2", "", "", ""});
  print("\033[1;1H\033[99M");
  assert_rows((const char *const[]) {"", "", "", "", ""});
}

static void private_modes(void **state)
{
  (void)state;
  print("\033[?1;25h");
  assert_true(fb_ctx.app_cursor_keys);
  assert_true(fb_ctx.cursor_visible);
  print("\033[?1l\033[?25l");
  assert_false(fb_ctx.app_cursor_keys);
  assert_false(fb_ctx.cursor_visible);
}

static void atlas_must_hold_every_glyph(void **state)
{
  (void)state;
  fb_console_atlas_t meta = {
      .pixels_size  = 4 * 16 * 8,
      .cell_w       = 8,
      .cell_h       = 16,
      .stride_bytes = 8,
      .bpp          = 8,
      .n_glyphs     = 4,
      .n_cp         = 128,
  };
  assert_true(atlas_meta_is_sane(&meta));
  meta.n_glyphs = 5;
  assert_false(atlas_meta_is_sane(&meta));
  meta.n_glyphs     = 1;
  meta.stride_bytes = 7;
  assert_false(atlas_meta_is_sane(&meta));
  meta.stride_bytes = 8;
  meta.bpp          = 32;
  assert_false(atlas_meta_is_sane(&meta));
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(huge_parameters_keep_the_cursor_inside, setup),
      cmocka_unit_test_setup(repeat_is_bounded, setup),
      cmocka_unit_test_setup(wraps_and_scrolls, setup),
      cmocka_unit_test_setup(line_feed_stays_in_the_region, setup),
      cmocka_unit_test_setup(reverse_line_feed_stays_in_the_region, setup),
      cmocka_unit_test_setup(insert_and_delete_lines, setup),
      cmocka_unit_test_setup(private_modes, setup),
      cmocka_unit_test_setup(atlas_must_hold_every_glyph, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
