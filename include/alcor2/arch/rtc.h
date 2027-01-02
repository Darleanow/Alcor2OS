/**
 * @file include/alcor2/arch/rtc.h
 * @brief Date and time of the CMOS real-time clock.
 */

#ifndef ALCOR2_RTC_H
#define ALCOR2_RTC_H

#include <alcor2/types.h>

/** @brief Read the clock. Call it when pit_get_ns() starts to count. */
void rtc_init(void);

/** @brief Date of the boot, in nanoseconds since 1970 (UTC). */
u64 rtc_boot_ns(void);

#endif
