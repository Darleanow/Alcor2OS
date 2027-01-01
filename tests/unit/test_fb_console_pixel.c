#include "../../src/kernel/drivers/fb_console/pixel.c"
#include "test_common.h"
#include <alcor2/drivers/console.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/types.h>
#include <string.h>

static u8        mock_fb_mem[800 * 600 * 4];
fb_console_ctx_t fb_ctx;
// For tests expecting g_fb name
#define g_fb fb_ctx

static void setup_fb(u16 bpp)
{
  g_fb.base     = mock_fb_mem;
  g_fb.width    = 800;
  g_fb.height   = 600;
  g_fb.bytes_pp = bytes_pp_from_bpp(bpp);
  g_fb.pitch    = 800 * g_fb.bytes_pp;
  memset(mock_fb_mem, 0, sizeof(mock_fb_mem));
}

static bool screen_is_blank(void)
{
  for(size_t i = 0; i < sizeof(mock_fb_mem); i++)
    if(mock_fb_mem[i] != 0)
      return false;
  return true;
}

static void test_fb_put_pixel_32(void **state)
{
  (void)state;
  setup_fb(32);
  fb_put_pixel(10, 10, 0x123456);
  const u8 *p = mock_fb_mem + 10 * g_fb.pitch + 10 * g_fb.bytes_pp;
  assert_int_equal(p[0], 0x56);
  assert_int_equal(p[1], 0x34);
  assert_int_equal(p[2], 0x12);
  assert_int_equal(p[3], 0xFF);
}

static void test_fb_put_pixel_24(void **state)
{
  (void)state;
  setup_fb(24);
  fb_put_pixel(10, 10, 0x123456);
  const u8 *p = mock_fb_mem + 10 * g_fb.pitch + 10 * g_fb.bytes_pp;
  assert_int_equal(p[0], 0x56);
  assert_int_equal(p[1], 0x34);
  assert_int_equal(p[2], 0x12);
  assert_int_equal(p[3], 0);
}

static void test_fb_put_pixel_16(void **state)
{
  (void)state;
  setup_fb(16);
  fb_put_pixel(10, 10, 0x123456);
  /* R 0x12 >> 3 = 0x02, G 0x34 >> 2 = 0x0D, B 0x56 >> 3 = 0x0A -> 0x11AA */
  const u8 *p = mock_fb_mem + 10 * g_fb.pitch + 10 * g_fb.bytes_pp;
  assert_int_equal(p[0], 0xAA);
  assert_int_equal(p[1], 0x11);
}

/* fb_put_pixel: no base -> no-op */
static void test_fb_put_pixel_no_base(void **state)
{
  (void)state;
  setup_fb(32);
  fb_ctx.base = NULL;
  fb_put_pixel(0, 0, 0xFF0000);
  assert_true(screen_is_blank());
}

/* fb_put_pixel: out-of-bounds -> no-op */
static void test_fb_put_pixel_oob(void **state)
{
  (void)state;
  setup_fb(32);
  fb_put_pixel(800, 0, 0xFF0000); /* x == width */
  fb_put_pixel(0, 600, 0xFF0000); /* y == height */
  assert_true(screen_is_blank());
}

/* fb_put_pixel: unknown bytes_pp -> default: return */
static void test_fb_put_pixel_unknown_bpp(void **state)
{
  (void)state;
  setup_fb(32);
  fb_ctx.bytes_pp = 5; /* unsupported */
  fb_put_pixel(0, 0, 0xFF0000);
  assert_true(screen_is_blank());
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(test_fb_put_pixel_32),
      cmocka_unit_test(test_fb_put_pixel_24),
      cmocka_unit_test(test_fb_put_pixel_16),
      cmocka_unit_test(test_fb_put_pixel_no_base),
      cmocka_unit_test(test_fb_put_pixel_oob),
      cmocka_unit_test(test_fb_put_pixel_unknown_bpp),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
