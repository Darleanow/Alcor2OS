/**
 * @file src/drivers/rtc/rtc.c
 * @brief CMOS real-time clock, read once at boot.
 */

#include <alcor2/arch/io.h>
#include <alcor2/arch/rtc.h>

#define CMOS_INDEX    0x70
#define CMOS_DATA     0x71

#define CMOS_STATUS_A 0x0A
#define A_UPDATING    0x80
#define CMOS_STATUS_B 0x0B
#define B_24_HOURS    0x02
#define B_BINARY      0x04
#define HOUR_PM       0x80

/* An update takes 2 ms, a port read about 1 us. */
#define UPDATE_RETRIES 10000
#define READ_RETRIES   10

typedef struct
{
  u8 second, minute, hour, day, month, year;
} rtc_time_t;

static u64 boot_ns = 0;

static u8  cmos_read(u8 reg)
{
  outb(CMOS_INDEX, reg);
  return inb(CMOS_DATA);
}

static rtc_time_t read_registers(void)
{
  for(int i = 0; i < UPDATE_RETRIES; i++)
    if(!(cmos_read(CMOS_STATUS_A) & A_UPDATING))
      break;
  return (rtc_time_t) {
      .second = cmos_read(0x00),
      .minute = cmos_read(0x02),
      .hour   = cmos_read(0x04),
      .day    = cmos_read(0x07),
      .month  = cmos_read(0x08),
      .year   = cmos_read(0x09),
  };
}

static bool same_time(const rtc_time_t *a, const rtc_time_t *b)
{
  return a->second == b->second && a->minute == b->minute &&
         a->hour == b->hour && a->day == b->day && a->month == b->month &&
         a->year == b->year;
}

/** @brief Days from 1970-01-01 to a date of the years 2000 to 2099. */
static u64 days_since_1970(u64 year, u64 month, u64 day)
{
  static const u16 before[] = {0,   31,  59,  90,  120, 151,
                               181, 212, 243, 273, 304, 334};
  u64              leaps    = (year - 1969) / 4;
  if(year % 4 == 0 && month > 2)
    leaps++;
  return (year - 1970) * 365 + leaps + before[month - 1] + day - 1;
}

/** @brief Seconds since 1970, 0 if there is no valid date. */
static u64 to_seconds(rtc_time_t t, u8 status_b)
{
  bool pm = !(status_b & B_24_HOURS) && (t.hour & HOUR_PM);
  if(!(status_b & B_24_HOURS))
    t.hour &= (u8)~HOUR_PM;

  if(!(status_b & B_BINARY)) {
    u8 *fields[] = {&t.second, &t.minute, &t.hour, &t.day, &t.month, &t.year};
    for(u64 i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
      *fields[i] = (u8)((*fields[i] >> 4) * 10 + (*fields[i] & 0x0F));
  }
  if(!(status_b & B_24_HOURS))
    t.hour = (u8)(t.hour % 12 + (pm ? 12 : 0));

  if(t.second > 59 || t.minute > 59 || t.hour > 23 || t.day < 1 || t.day > 31 ||
     t.month < 1 || t.month > 12 || t.year > 99)
    return 0;
  u64 days = days_since_1970(2000ULL + t.year, t.month, t.day);
  return ((days * 24 + t.hour) * 60 + t.minute) * 60 + t.second;
}

void rtc_init(void)
{
  /* Two equal reads: no update happened in the middle of them. */
  rtc_time_t now = read_registers();
  for(int i = 0; i < READ_RETRIES; i++) {
    rtc_time_t previous = now;
    now                 = read_registers();
    if(same_time(&now, &previous))
      break;
  }
  boot_ns = to_seconds(now, cmos_read(CMOS_STATUS_B)) * 1000000000ULL;
}

u64 rtc_boot_ns(void)
{
  return boot_ns;
}
