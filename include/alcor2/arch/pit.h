/**
 * @file include/alcor2/arch/pit.h
 * @brief 8253/8254 PIT (Programmable Interval Timer) driver.
 *
 * Configures the PIT for periodic timer interrupts and tracks system ticks.
 */

#ifndef ALCOR2_PIT_H
#define ALCOR2_PIT_H

#include <alcor2/types.h>

/** @brief Default tick rate in Hz (idle/system rate). */
#define PIT_TICK_HZ 250u

/** @brief Elevated tick rate for latency-sensitive apps. */
#define PIT_TICK_HZ_FAST 1000u

/**
 * ioctl(0, ALCOR2_IOC_TIMER_FAST, &uint32_t on): ask for the elevated rate, or
 * stop to. The end of the process also stops it. Mirrors musl `_IOW('T', 1,
 * uint32_t)`.
 */
#define ALCOR2_IOC_TIMER_FAST ((1U << 30) | (0x54U << 8) | 1U | (4U << 16))

/** @brief Program the PIT and install the timer IRQ handler. */
void pit_init(u32 frequency);

/** @brief Change the tick rate, clamped to what the PIT can do. */
void pit_set_frequency(u32 frequency);

/** @brief Run the scheduler on each tick (enable preemption). */
void pit_enable_sched(void);

/**
 * @brief Monotonic time since init, continuous across rate changes.
 * @return Nanoseconds elapsed.
 */
u64 pit_get_ns(void);

#endif
