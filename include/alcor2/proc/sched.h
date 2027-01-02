/**
 * @file include/alcor2/proc/sched.h
 * @brief Minimal scheduler API for drivers and low-level kernel code.
 *
 * Drivers must not include proc.h (which pulls in VFS, termios, etc.).
 * This header exposes only what hardware interrupt handlers need.
 */

#ifndef ALCOR2_PROC_SCHED_H
#define ALCOR2_PROC_SCHED_H

#include <alcor2/types.h>

/* Forward declaration only - drivers must not dereference proc_t fields. */
typedef struct proc proc_t;

/** @brief Timer tick: end the waits that are over, request a reschedule. */
void proc_tick(void);

/** @brief Run the scheduler; switch to the next ready process. */
void proc_schedule(void);

/** @brief Return the currently running process, or NULL in early boot. */
proc_t *proc_current(void);

/** @brief Return the name string of @p p (NULL-safe). */
const char *proc_name(const proc_t *p);

/** @brief Start a process that only runs @p body, in the kernel. @p body never
 * returns. */
bool proc_kernel_thread(const char *name, void (*body)(void));

/** @brief Exit the current process with @p code. Does not return. */
void proc_exit(i64 code) __attribute__((noreturn));

/**
 * @brief Sleep until @ref proc_wakeup is called on @p channel.
 *
 * Any address can be a channel. Check the condition with interrupts disabled,
 * sleep, then check it again: a wake-up does not promise that it holds.
 * Returns with interrupts disabled.
 *
 * @param deadline  Time limit, compared to ::pit_get_ns. 0 for none.
 * @return 0, or @c -ETIMEDOUT once the time limit is reached.
 */
i64 proc_sleep(const void *channel, u64 deadline);

/** @brief Like @ref proc_sleep, but also returns @c -ERESTART on a signal. */
i64 proc_wait(const void *channel, u64 deadline);

/** @brief Wake every process that sleeps on @p channel. Safe from IRQ. */
void proc_wakeup(const void *channel);

/** @brief Tell the waiting processes that a file became ready. Safe from IRQ.
 */
void proc_io_event(void);

/** @brief Number of @ref proc_io_event calls so far. */
u32 proc_io_events(void);

/**
 * @brief Wait for the next @ref proc_io_event.
 *
 * Read @p seen with @ref proc_io_events before checking the files: an event
 * that comes in between is not missed. Returns like @ref proc_wait, with
 * interrupts enabled.
 */
i64 proc_wait_io(u32 seen, u64 deadline);

/** @name What a program changes for everyone while it runs
 * @{ */
#define MODE_KEY_RELEASES   (1u << 0) /**< The keyboard also reports them. */
#define MODE_MOUSE_RELATIVE (1u << 1)
#define MODE_FAST_TIMER     (1u << 2)
#define MODE_OWN_SCREEN     (1u << 3) /**< The console does not draw. */
#define MODE_ALL            0xFu
/** @} */

/** @brief Turn modes on for the current process, or off. A mode stays on as
 * long as a process that asked for it lives. */
void proc_set_modes(u32 modes, bool on);

#endif /* ALCOR2_PROC_SCHED_H */
