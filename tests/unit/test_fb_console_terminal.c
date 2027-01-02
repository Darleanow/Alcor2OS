/* Escape sequences seen from the cell grid, and what is drawn for them. */

#include "test_common.h"

#include <alcor2/drivers/fb_console.h>
#include <alcor2/types.h>
#include <stdlib.h>
#include <string.h>

#include <kernel/drivers/fb_console/internal.h>

#define COLS 10
#define ROWS 5

void             *kmalloc(u64 size)
{
  return malloc(size);
}

void kfree(void *ptr)
{
  free(ptr);
}

static int       drawn;
static fb_cell_t last_drawn;
void             draw_cell(const fb_cell_t *c, int col, int row)
{
  assert_in_range(col, 0, COLS - 1);
  assert_in_range(row, 0, ROWS - 1);
  drawn++;
  last_drawn = *c;
}

void clear_framebuffer(void) {}

u8   bytes_pp_from_bpp(u16 bpp)
{
  return (u8)(bpp / 8);
}

static u64 now_ns;
u64        pit_get_ns(void)
{
  return now_ns;
}

bool arrow_moved(void)
{
  return false;
}

static bool arrow_over; /* covers cell (1, 1) */
static int  arrow_draws;
bool        arrow_begin(void)
{
  return false;
}
bool arrow_covers(int col, int row)
{
  return arrow_over && col == 1 && row == 1;
}
void arrow_draw(void)
{
  arrow_draws++;
}
void arrow_forget(void) {}

static int cells_drawn(void)
{
  drawn = 0;
  render();
  return drawn;
}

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
  (void)state;
  kfree(fb_ctx.cells);
  kfree(fb_ctx.shown);
  memset(&fb_ctx, 0, sizeof(fb_ctx));
  fb_ctx.cur_fg         = 0xFFFFFF;
  fb_ctx.blink_on       = true;
  fb_ctx.cursor_visible = true;
  assert_true(grid_resize(COLS, ROWS));
  forget_screen();
  arrow_over  = false;
  arrow_draws = 0;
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

static void draws_only_what_changed(void **state)
{
  (void)state;
  assert_int_equal(cells_drawn(), ROWS * COLS);
  assert_int_equal(cells_drawn(), 0);
  print("ab");
  assert_int_equal(cells_drawn(), 3); /* and the caret */
  print("\rab");
  assert_int_equal(cells_drawn(), 0);
  print("\033[7m\033[2;1Hc");
  assert_int_equal(cells_drawn(), 3); /* the caret was on the first row */
  print("\033[?25l");
  assert_int_equal(cells_drawn(), 1);
  assert_int_equal(last_drawn.cp, ' ');

  /* Scrolled lines: a blank cell stays as it is */
  print("\033[m\033[5;1H\n");
  assert_int_equal(cells_drawn(), 3); /* ab and c, then c has left */
}

static int cells_at_tick(u64 ms)
{
  drawn  = 0;
  now_ns = ms * 1000000;
  fb_console_tick();
  return drawn;
}

/* The shell rewrites its line with several writes: the caret must not be seen
 * at the start of the line in between */
static void waits_for_the_end_of_an_update(void **state)
{
  (void)state;
  now_ns = 0;
  fb_console_write("$ ab", 4);
  assert_int_equal(cells_at_tick(4), ROWS * COLS);

  now_ns = 10000000;
  fb_console_write("\r\033[K", 4);
  assert_int_equal(cells_at_tick(11), 0);
  fb_console_write("$ abc", 5);
  assert_int_equal(cells_at_tick(12), 0);
  assert_int_equal(cells_at_tick(14), 2); /* c and the caret */

  /* Without a pause */
  int ticks = 0;
  now_ns    = 100000000;
  do {
    fb_console_write("x", 1);
    ticks++;
  } while(cells_at_tick(100 + (u64)ticks) == 0);
  assert_in_range(ticks, 16, 18);
}

static void reverse_blink_and_caret(void **state)
{
  (void)state;
  print("\033[?25l");
  cells_drawn();
  print("\033[5;7mx");
  assert_int_equal(cells_drawn(), 1);
  assert_int_equal(last_drawn.fg, 0);
  assert_int_equal(last_drawn.bg, 0xFFFFFF);
  assert_int_equal(last_drawn.attr, 0);
  fb_ctx.blink_on = false;
  assert_int_equal(cells_drawn(), 1);
  assert_int_equal(last_drawn.cp, ' ');

  /* The caret stays visible on a reversed cell */
  fb_ctx.blink_on = true;
  cells_drawn();
  print("\033[?25h\r");
  assert_int_equal(cells_drawn(), 1);
  assert_int_equal(last_drawn.fg, 0xFFFFFF);
}

static void history_comes_back(void **state)
{
  (void)state;
  print("0\n1\n2\n3\n4\n5\n6");
  assert_rows((const char *const[]) {"2", "3", "4", "5", "6"});
  cells_drawn();
  fb_console_scrollback_up(1);
  assert_true(apply_scroll_request());
  assert_int_equal(cells_drawn(), ROWS + 1); /* the caret is hidden */
  assert_int_equal(fb_ctx.shown[0].cp, '1');
  fb_console_scrollback_up(50);
  assert_true(apply_scroll_request());
  assert_int_equal(fb_ctx.view, 2);
  fb_console_scrollback_up(1);
  assert_false(apply_scroll_request());
  fb_console_scrollback_down(9);
  assert_true(apply_scroll_request());
  assert_int_equal(fb_ctx.view, 0);

  for(int i = 0; i < 2 * HISTORY_ROWS; i++)
    print("x\n");
  print("\033[2J\033[HY");
  assert_int_equal(fb_ctx.history, HISTORY_ROWS);
  assert_int_equal(cell_at(0, 0)->cp, 'Y');
  assert_int_equal(cell_at(0, -HISTORY_ROWS)->cp, 'x');
}

static void arrow_stays_above_the_cells(void **state)
{
  (void)state;
  cells_drawn();
  arrow_over = true;
  print("\033[1;2Ha");
  cells_drawn();
  assert_int_equal(arrow_draws, 0);
  print("\033[2;2Hb");
  cells_drawn();
  assert_int_equal(arrow_draws, 1);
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
      cmocka_unit_test_setup(draws_only_what_changed, setup),
      cmocka_unit_test_setup(waits_for_the_end_of_an_update, setup),
      cmocka_unit_test_setup(reverse_blink_and_caret, setup),
      cmocka_unit_test_setup(history_comes_back, setup),
      cmocka_unit_test_setup(arrow_stays_above_the_cells, setup),
      cmocka_unit_test_setup(atlas_must_hold_every_glyph, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
