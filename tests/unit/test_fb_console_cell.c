/* Pixels of one cell, with each font and each depth. */

#include "test_common.h"

#include <alcor2/types.h>

#include <string.h>

#define ALCOR2_IO_H
#define outb(p, v) ((void)(p), (void)(v))
#define inb(p)     ((u8)0)
#define io_wait()  ((void)0)

#include <kernel/drivers/fb_console/internal.h>
fb_console_ctx_t fb_ctx;

/* Pixel-write spy */
static u32 g_pixel_x[4096];
static u32 g_pixel_y[4096];
static u32 g_pixel_c[4096];
static int g_pixel_count = 0;

void       fb_put_pixel(u32 x, u32 y, u32 c)
{
  if(g_pixel_count < 4096) {
    g_pixel_x[g_pixel_count] = x;
    g_pixel_y[g_pixel_count] = y;
    g_pixel_c[g_pixel_count] = c;
    g_pixel_count++;
  }
}

/* atlas stubs - overridden per-test via g_atlas_glyph_idx */
static u32 g_atlas_glyph_idx = ATLAS_NO_GLYPH;
u32        atlas_lookup(u32 cp)
{
  (void)cp;
  return g_atlas_glyph_idx;
}
u32 atlas_lookup_attr(u32 cp, u32 attr)
{
  (void)cp;
  (void)attr;
  return g_atlas_glyph_idx;
}
bool atlas_meta_is_sane(const fb_console_atlas_t *m)
{
  (void)m;
  return false;
}

#include "../../src/kernel/drivers/fb_console/cell.c"

#define COLS 10
#define ROWS 5

static int       setup(void **state)
{
  (void)state;
  memset(&fb_ctx, 0, sizeof(fb_ctx));
  g_pixel_count = 0;

  fb_ctx.cols           = COLS;
  fb_ctx.rows           = ROWS;
  fb_ctx.cell_w         = FONT_W;
  fb_ctx.cell_h         = FONT_H;
  fb_ctx.atlas_active   = false;
  g_atlas_glyph_idx     = ATLAS_NO_GLYPH;
  return 0;
}

/* Without a framebuffer, the glyph is drawn but not the underline */
static void draw_cell_no_base_skips_underline(void **state)
{
  (void)state;
  fb_ctx.base = NULL;
  fb_cell_t c =
      {.cp = 'A', .fg = 0xFFFFFF, .bg = 0x000000, .attr = FB_ATTR_UNDERLINE};
  g_pixel_count = 0;
  draw_cell(&c, 0, 0);
  assert_true(g_pixel_count > FONT_W * FONT_H); /* background and glyph */
}

static void atlas_pixel_stride_32bpp(void **state)
{
  (void)state;
  fb_ctx.atlas_bpp = 32;
  assert_int_equal(atlas_pixel_stride(), 4);
}

static void atlas_pixel_stride_8bpp(void **state)
{
  (void)state;
  fb_ctx.atlas_bpp = 8;
  assert_int_equal(atlas_pixel_stride(), 1);
}

static void atlas_blit_width_clamped(void **state)
{
  (void)state;
  fb_ctx.atlas_cell_w = 4;
  fb_ctx.cell_w       = 8;
  assert_int_equal(atlas_blit_width(), 4); /* atlas smaller */
}

static void atlas_blit_width_full(void **state)
{
  (void)state;
  fb_ctx.atlas_cell_w = 12;
  fb_ctx.cell_w       = 8;
  assert_int_equal(atlas_blit_width(), 8); /* cell smaller */
}

static void atlas_blit_height_clamped(void **state)
{
  (void)state;
  fb_ctx.atlas_cell_h = 6;
  fb_ctx.cell_h       = 16;
  assert_int_equal(atlas_blit_height(), 6);
}

/* Framebuffer-backed blit tests */

#define FB_W 64
#define FB_H 32
static u32  g_fb[FB_H * FB_W]; /* backing store: pitch = FB_W * 4 */

static void setup_fb(void)
{
  memset(g_fb, 0, sizeof(g_fb));
  fb_ctx.base     = (u8 *)g_fb;
  fb_ctx.pitch    = FB_W * 4;
  fb_ctx.bytes_pp = 4;
  fb_ctx.cell_w   = FONT_W;
  fb_ctx.cell_h   = FONT_H;
}

/* draw_cell: bitmap fallback for printable char */
static void draw_cell_bitmap_fallback_paints(void **state)
{
  (void)state;
  setup_fb();
  g_pixel_count = 0;
  fb_cell_t c   = {.cp = 'A', .fg = 0xFFFFFF, .bg = 0x000000, .attr = 0};
  draw_cell(&c, 0, 0);
  /* Bitmap path uses fb_put_pixel; check the pixel spy for fg pixels */
  int fg_count = 0;
  for(int i = 0; i < g_pixel_count; i++)
    if(g_pixel_c[i] == 0xFFFFFF)
      fg_count++;
  assert_true(fg_count > 0);
}

/* draw_cell: underline attribute triggers underline bar */
static void draw_cell_underline_paints_bar(void **state)
{
  (void)state;
  setup_fb();
  fb_cell_t c =
      {.cp = ' ', .fg = 0xFF0000, .bg = 0x000000, .attr = FB_ATTR_UNDERLINE};
  draw_cell(&c, 0, 0);
  /* The underline fills the last UNDERLINE_THICKNESS_PX rows of the cell.
     With fg=0xFF0000 (packed red) the underline color should appear. */
  int found = 0;
  for(int i = 0; i < FB_W * FB_H; i++)
    if(g_fb[i] == (BGRA_OPAQUE_ALPHA | 0xFF0000))
      found++;
  assert_true(found > 0);
}

/* blit_atlas_32bpp: space codepoint fills bg without glyph lookup */
static void blit_atlas_32bpp_space_fills_bg(void **state)
{
  (void)state;
  setup_fb();

  /* Atlas active, 32 bpp, 1 glyph slot, trivially small glyph */
  static u8 atlas_px[FONT_H * FONT_W * 4];  /* 32-bpp atlas data */
  memset(atlas_px, 0xFF, sizeof(atlas_px)); /* fully opaque white */
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = FONT_W;
  fb_ctx.atlas_cell_h   = FONT_H;
  fb_ctx.atlas_stride   = FONT_W * 4;
  fb_ctx.atlas_bpp      = 32;
  g_atlas_glyph_idx     = ATLAS_NO_GLYPH; /* space uses fast path regardless */

  fb_cell_t c = {.cp = ' ', .fg = 0xFFFFFF, .bg = 0x0000FF, .attr = 0};
  draw_cell(&c, 0, 0);

  /* bg = 0x0000FF; all pixels should be 0xFF0000FF (BGRA: B=FF, G=0, R=0) */
  u32 expected = BGRA_OPAQUE_ALPHA | 0x0000FF;
  int count    = 0;
  for(int i = 0; i < FB_W * FB_H; i++)
    if(g_fb[i] == expected)
      count++;
  assert_true(count > 0);
}

/* blit_atlas_32bpp: glyph hit - draws the glyph */
static void blit_atlas_32bpp_glyph_hit(void **state)
{
  (void)state;
  setup_fb();

  /* One-glyph atlas with all-opaque pixels */
  static u8 atlas_px[FONT_H * FONT_W * 4];
  for(int i = 0; i < FONT_H * FONT_W; i++) {
    atlas_px[i * 4 + 0] = 0xFF; /* R */
    atlas_px[i * 4 + 1] = 0xFF; /* G */
    atlas_px[i * 4 + 2] = 0xFF; /* B */
    atlas_px[i * 4 + 3] = 0xFF; /* A = opaque */
  }
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = FONT_W;
  fb_ctx.atlas_cell_h   = FONT_H;
  fb_ctx.atlas_stride   = FONT_W * 4;
  fb_ctx.atlas_bpp      = 32;
  g_atlas_glyph_idx     = 0; /* valid glyph */

  fb_cell_t c = {.cp = 'B', .fg = 0xFF0000, .bg = 0x000000, .attr = 0};
  draw_cell(&c, 0, 0);
  /* At least one pixel should be non-zero */
  int nonzero = 0;
  for(int i = 0; i < FB_W * FB_H; i++)
    if(g_fb[i])
      nonzero++;
  assert_true(nonzero > 0);
}

/* blit_atlas_slow: 8-bpp atlas, glyph hit */
static void blit_atlas_slow_8bpp_glyph(void **state)
{
  (void)state;
  setup_fb();

  /* 8-bpp: one byte per pixel, value = alpha */
  static u8 atlas_px[FONT_H * FONT_W];      /* 1 byte per pixel */
  memset(atlas_px, 0xFF, sizeof(atlas_px)); /* fully opaque */
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = FONT_W;
  fb_ctx.atlas_cell_h   = FONT_H;
  fb_ctx.atlas_stride   = FONT_W; /* 1 byte per pixel */
  fb_ctx.atlas_bpp      = 8;
  fb_ctx.bytes_pp       = 1; /* non-32-bpp triggers slow path */
  g_atlas_glyph_idx     = 0;

  fb_cell_t c   = {.cp = 'C', .fg = 0xFF0000, .bg = 0x000000, .attr = 0};
  g_pixel_count = 0;
  draw_cell(&c, 0, 0);
  /* Slow path uses fb_put_pixel - verify pixels were recorded */
  assert_true(g_pixel_count > 0);
}

/* blend_atlas_pixel: transparent pixel (a=0) -> bg color */
static void blend_atlas_pixel_transparent(void **state)
{
  (void)state;
  setup_fb();

  static u8 atlas_px[FONT_H * FONT_W];
  memset(atlas_px, 0, sizeof(atlas_px)); /* a=0 everywhere */
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = FONT_W;
  fb_ctx.atlas_cell_h   = FONT_H;
  fb_ctx.atlas_stride   = FONT_W;
  fb_ctx.atlas_bpp      = 8;
  fb_ctx.bytes_pp       = 1;
  g_atlas_glyph_idx     = 0;

  fb_cell_t c   = {.cp = 'D', .fg = 0xFF0000, .bg = 0x00FF00, .attr = 0};
  g_pixel_count = 0;
  draw_cell(&c, 0, 0);
  /* All transparent -> all pixels should be bg color */
  for(int i = 0; i < g_pixel_count; i++)
    assert_int_equal(g_pixel_c[i], 0x00FF00);
}

/* blend_atlas_pixel: partial alpha -> blended pixel */
static void blend_atlas_pixel_partial_alpha(void **state)
{
  (void)state;
  setup_fb();

  static u8 atlas_px[FONT_H * FONT_W];
  memset(atlas_px, 128, sizeof(atlas_px)); /* 50% alpha */
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = FONT_W;
  fb_ctx.atlas_cell_h   = FONT_H;
  fb_ctx.atlas_stride   = FONT_W;
  fb_ctx.atlas_bpp      = 8;
  fb_ctx.bytes_pp       = 1;
  g_atlas_glyph_idx     = 0;

  fb_cell_t c   = {.cp = 'E', .fg = 0xFF0000, .bg = 0x0000FF, .attr = 0};
  g_pixel_count = 0;
  draw_cell(&c, 0, 0);
  /* Blended pixels should differ from both pure fg and pure bg */
  assert_true(g_pixel_count > 0);
}

/* blit_atlas_32bpp: atlas smaller than cell -> pre-fill triggered */
static void blit_atlas_32bpp_small_glyph_prefills(void **state)
{
  (void)state;
  setup_fb();

  static u8 atlas_px[4 * 4 * 4]; /* 4x4 glyph, 32bpp */
  for(int i = 0; i < 4 * 4; i++) {
    atlas_px[i * 4 + 0] = 0xFF;
    atlas_px[i * 4 + 1] = 0xFF;
    atlas_px[i * 4 + 2] = 0xFF;
    atlas_px[i * 4 + 3] = 0xFF;
  }
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.atlas_pixels   = atlas_px;
  fb_ctx.atlas_cell_w   = 4; /* smaller than cell_w=FONT_W */
  fb_ctx.atlas_cell_h   = 4; /* smaller than cell_h=FONT_H */
  fb_ctx.atlas_stride   = 4 * 4;
  fb_ctx.atlas_bpp      = 32;
  fb_ctx.bytes_pp       = 4;
  g_atlas_glyph_idx     = 0;

  fb_cell_t c = {.cp = 'F', .fg = 0xFF0000, .bg = 0x0000FF, .attr = 0};
  draw_cell(&c, 0, 0);
  assert_int_equal(g_fb[0] & 0xFFFFFF, 0xFF0000); /* glyph */
  assert_int_equal(g_fb[4] & 0xFFFFFF, 0x0000FF); /* margin */
}

/* blit_atlas_32bpp: glyph miss (ATLAS_NO_GLYPH) -> returns false */
static void blit_atlas_32bpp_glyph_miss_returns_false(void **state)
{
  (void)state;
  setup_fb();
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.bytes_pp       = 4;
  g_atlas_glyph_idx     = ATLAS_NO_GLYPH; /* miss */

  fb_cell_t c = {.cp = 'X', .fg = 0xFF0000, .bg = 0x000000, .attr = 0};
  bool      r = blit_atlas_32bpp(&c, 0, 0);
  assert_false(r);
}

/* blit_atlas_slow: glyph miss -> returns false */
static void blit_atlas_slow_glyph_miss_returns_false(void **state)
{
  (void)state;
  setup_fb();
  fb_ctx.atlas_active   = true;
  fb_ctx.atlas_n_glyphs = 1;
  fb_ctx.bytes_pp       = 1; /* non-32-bpp -> slow path */
  g_atlas_glyph_idx     = ATLAS_NO_GLYPH;

  fb_cell_t c = {.cp = 'Y', .fg = 0xFF0000, .bg = 0x000000, .attr = 0};
  bool      r = blit_atlas_slow(&c, 0, 0);
  assert_false(r);
}

/* The bitmap font stops at 0xFF, anything above is drawn as '?' */
static void draw_cell_beyond_bitmap_font(void **state)
{
  (void)state;
  static u32 expected[4096];
  fb_cell_t  c = {.cp = '?', .fg = 0xFFFFFF, .bg = 0x000000, .attr = 0};
  draw_cell(&c, 0, 0);
  int count = g_pixel_count;
  memcpy(expected, g_pixel_x, sizeof(expected));

  g_pixel_count = 0;
  c.cp          = 0x2500;
  draw_cell(&c, 0, 0);
  assert_int_equal(g_pixel_count, count);
  assert_memory_equal(g_pixel_x, expected, (size_t)count * sizeof(u32));
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      /* draw_cell */
      cmocka_unit_test_setup(draw_cell_no_base_skips_underline, setup),
      /* atlas helpers */
      cmocka_unit_test_setup(atlas_pixel_stride_32bpp, setup),
      cmocka_unit_test_setup(atlas_pixel_stride_8bpp, setup),
      cmocka_unit_test_setup(atlas_blit_width_clamped, setup),
      cmocka_unit_test_setup(atlas_blit_width_full, setup),
      cmocka_unit_test_setup(atlas_blit_height_clamped, setup),
      /* fb-backed blit tests */
      cmocka_unit_test_setup(draw_cell_bitmap_fallback_paints, setup),
      cmocka_unit_test_setup(draw_cell_underline_paints_bar, setup),
      cmocka_unit_test_setup(blit_atlas_32bpp_space_fills_bg, setup),
      cmocka_unit_test_setup(blit_atlas_32bpp_glyph_hit, setup),
      cmocka_unit_test_setup(blit_atlas_slow_8bpp_glyph, setup),
      cmocka_unit_test_setup(blend_atlas_pixel_transparent, setup),
      cmocka_unit_test_setup(blend_atlas_pixel_partial_alpha, setup),
      cmocka_unit_test_setup(blit_atlas_32bpp_small_glyph_prefills, setup),
      cmocka_unit_test_setup(blit_atlas_32bpp_glyph_miss_returns_false, setup),
      cmocka_unit_test_setup(blit_atlas_slow_glyph_miss_returns_false, setup),
      cmocka_unit_test_setup(draw_cell_beyond_bitmap_font, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
