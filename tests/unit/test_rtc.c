#include "test_common.h"

#include <alcor2/types.h>

#define ALCOR2_IO_H

static u8  g_cmos[16];
static u8  g_index;
static int g_reads;
static int g_tick_at; /* The seconds change at this read */

static void outb(u16 port, u8 val)
{
  assert_int_equal(port, 0x70);
  g_index = val;
}
static u8 inb(u16 port)
{
  assert_int_equal(port, 0x71);
  if(++g_reads == g_tick_at) {
    g_cmos[0] = 0;
    g_cmos[2]++;
  }
  return g_cmos[g_index];
}

#include "../../src/drivers/rtc/rtc.c"

static int setup(void **state)
{
  (void)state;
  g_reads   = 0;
  g_tick_at = 0;
  return 0;
}

static u64 boot_seconds(
    u8 year, u8 month, u8 day, u8 hour, u8 minute, u8 second, u8 status
)
{
  g_cmos[0]  = second;
  g_cmos[2]  = minute;
  g_cmos[4]  = hour;
  g_cmos[7]  = day;
  g_cmos[8]  = month;
  g_cmos[9]  = year;
  g_cmos[10] = 0;
  g_cmos[11] = status;
  rtc_init();
  return rtc_boot_ns() / 1000000000ULL;
}

/* The expected values come from "date -u +%s -d ..." */
static void reads_every_format(void **state)
{
  (void)state;
  const u64 want = 1782918245; /* 2026-07-01 15:04:05 */
  assert_int_equal(boot_seconds(26, 7, 1, 15, 4, 5, 0x06), want);
  assert_int_equal(boot_seconds(0x26, 7, 1, 0x15, 4, 5, 0x02), want);
  assert_int_equal(boot_seconds(0x26, 7, 1, 0x83, 4, 5, 0x00), want);
  assert_int_equal(boot_seconds(26, 7, 1, 0x83, 4, 5, 0x04), want);
}

static void noon_and_midnight_of_12_hours(void **state)
{
  (void)state;
  u64 midnight = boot_seconds(0x26, 7, 1, 0x12, 0, 0, 0);
  assert_int_equal(midnight, 1782864000);
  assert_int_equal(boot_seconds(0x26, 7, 1, 0x92, 0, 0, 0), midnight + 43200);
}

static void counts_the_leap_days(void **state)
{
  (void)state;
  assert_int_equal(boot_seconds(0, 1, 1, 0, 0, 0, 6), 946684800);
  assert_int_equal(boot_seconds(24, 2, 29, 0, 0, 0, 6), 1709164800);
  assert_int_equal(boot_seconds(24, 3, 1, 0, 0, 0, 6), 1709251200);
  assert_int_equal(boot_seconds(25, 1, 1, 0, 0, 0, 6), 1735689600);
}

static void reads_again_after_an_update(void **state)
{
  (void)state;
  g_tick_at = 4; /* between the seconds and the minutes, 10:59 -> 11:00 */
  assert_int_equal(
      boot_seconds(26, 7, 1, 0, 10, 59, 6), 1782864000 + 11 * 60
  );
}

static void without_a_clock_starts_in_1970(void **state)
{
  (void)state;
  assert_int_equal(boot_seconds(0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF), 0);
  g_cmos[10] = 0xFF; /* always updating: must not wait forever */
  rtc_init();
  assert_int_equal(rtc_boot_ns(), 0);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(reads_every_format, setup),
      cmocka_unit_test_setup(noon_and_midnight_of_12_hours, setup),
      cmocka_unit_test_setup(counts_the_leap_days, setup),
      cmocka_unit_test_setup(reads_again_after_an_update, setup),
      cmocka_unit_test_setup(without_a_clock_starts_in_1970, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
