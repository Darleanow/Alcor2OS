/**
 * @file include/alcor2/drivers/klog.h
 * @brief Log of the kernel on the debug port, which QEMU writes to a file.
 *
 * For what must not be drawn over the terminal of the programs. Nothing happens
 * without a host that listens.
 */

#ifndef ALCOR2_DRIVERS_KLOG_H
#define ALCOR2_DRIVERS_KLOG_H

#include <stdarg.h>

/** @brief Write a formatted message, see kvprintf(). */
__attribute__((format(printf, 1, 2))) void klogf(const char *fmt, ...);

void                                       klog_putc(char c);

/** @brief Format a message, one character at a time. Knows %s %c %d %u %x %%
 * and the modifier l, without widths. */
void kvprintf(void (*put)(char c), const char *fmt, va_list args);

#endif
