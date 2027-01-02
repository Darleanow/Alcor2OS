/**
 * @file src/kernel/process/sched.c
 * @brief Scheduler: sleep, wake up, and switch between processes.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/gdt.h>
#include <alcor2/arch/pit.h>
#include <alcor2/errno.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/signal.h>

#include "internal.h"

/** @brief Set by proc_tick; syscall exit runs proc_schedule when true. */
static volatile bool need_resched = false;
/** @brief A process was woken since the last interrupt. */
static volatile bool woken = false;

/** @brief Current kernel stack for syscall entry. */
u64 current_kernel_rsp = 0;

/** @brief Number of calls of proc_io_event, and what proc_wait_io sleeps on. */
static volatile u32 io_events;
/** @brief Stack of a thread that ended, still in use until the next switch. */
static void *retired_stack;

/* In context.asm. The registers are on the stacks. */
extern void context_switch(u64 *old_rsp, u64 new_rsp);
extern void context_switch_first(u64 new_rsp);

void        proc_retire_stack(void *stack)
{
  kfree(retired_stack);
  retired_stack = stack;
}

void proc_tick(void)
{
  need_resched = true;
  u64 now      = pit_get_ns();
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_BLOCKED && p->wake_at && now >= p->wake_at)
      p->state = PROC_STATE_READY;
  }
}

static i64 sleep_on(const void *channel, u64 deadline, bool locked)
{
  proc_t *p = current_proc;
  if(deadline && pit_get_ns() >= deadline)
    return -ETIMEDOUT;
  p->wait_channel = channel;
  p->wake_at      = deadline;
  p->wait_locked  = locked;
  p->state        = PROC_STATE_BLOCKED;
  proc_schedule();
  cpu_disable_interrupts();
  p->wait_channel = NULL;
  p->wake_at      = 0;
  p->wait_locked  = false;
  return deadline && pit_get_ns() >= deadline ? -ETIMEDOUT : 0;
}

i64 proc_sleep(const void *channel, u64 deadline)
{
  return sleep_on(channel, deadline, true);
}

i64 proc_wait(const void *channel, u64 deadline)
{
  if(proc_has_signal(current_proc))
    return -ERESTART;
  i64 ret = sleep_on(channel, deadline, false);
  return proc_has_signal(current_proc) ? -ERESTART : ret;
}

void proc_wakeup(const void *channel)
{
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_BLOCKED && p->wait_channel == channel) {
      p->state = PROC_STATE_READY;
      woken    = true;
    }
  }
}

void proc_io_event(void)
{
  io_events = io_events + 1;
  proc_wakeup((const void *)&io_events);
}

u32 proc_io_events(void)
{
  return io_events;
}

i64 proc_wait_io(u32 seen, u64 deadline)
{
  i64 ret = 0;
  cpu_disable_interrupts();
  if(io_events == seen)
    ret = proc_wait((const void *)&io_events, deadline);
  cpu_enable_interrupts();
  return ret;
}

void proc_irq_return(void)
{
  if(woken)
    need_resched = true; /* do not keep a device waiting until the next tick */
  woken = false;
  proc_check_resched();

  int signum = current_proc ? proc_fatal_signal(current_proc) : 0;
  if(signum)
    proc_exit_group(-signum);
}

void proc_check_resched(void)
{
  if(need_resched) {
    need_resched = false;
    proc_schedule();
  }
}

void proc_schedule(void)
{
  cpu_disable_interrupts();

  if(retired_stack &&
     (!current_proc || retired_stack != current_proc->kernel_stack))
    proc_retire_stack(NULL);

  /* Find next ready process */
  proc_t *next = NULL;

  /* Simple round-robin: start from current+1 */
  int start = current_proc ? (int)(current_proc - proc_table) : -1;

  for(int i = 1; i <= PROC_MAX; i++) {
    int idx = (start + i) % PROC_MAX;
    /* In C, % of negative numbers is negative, but start+i >= 0 because
     * start>=-1 and i>=1 */
    if(proc_table[idx].state == PROC_STATE_READY) {
      next = &proc_table[idx];
      break;
    }
  }

  if(!next) {
    /* If the current process is still runnable (just yielding cooperatively),
     * let it keep running - no context switch needed. */
    if(current_proc && current_proc->state == PROC_STATE_RUNNING) {
      cpu_enable_interrupts();
      return;
    }

    /* All procs blocked: HLT until an IRQ fires, then re-scan for READY.
     * IRQs (timer, keyboard, ATA completion) can flip a process to READY by
     * waking a sleeper. */
    for(;;) {
      cpu_enable_interrupts();
      __asm__ volatile("hlt");
      cpu_disable_interrupts();

      for(int i = 0; i < PROC_MAX; i++) {
        if(proc_table[i].state == PROC_STATE_READY) {
          proc_switch(&proc_table[i]);
          return;
        }
      }
    }
  }

  proc_switch(next);
}

/* Address space, kernel stack, TLS and FPU state, then the registers. */
void proc_switch(proc_t *next)
{
  if(next == current_proc) {
    next->state = PROC_STATE_RUNNING;
    cpu_enable_interrupts();
    return;
  }

  proc_t *prev = current_proc;

  if(prev) {
    prev->fs_base = cpu_get_fs_base();
    fpu_save(&prev->fpu);
  }

  if(prev && prev->state == PROC_STATE_RUNNING) {
    prev->state = PROC_STATE_READY;
  }
  next->state  = PROC_STATE_RUNNING;
  current_proc = next;

  tss_set_rsp0((u64)next->kernel_stack_top);
  current_kernel_rsp = (u64)next->kernel_stack_top;

  if(!prev || prev->cr3 != next->cr3)
    vmm_switch(next->cr3);
  fpu_restore(&next->fpu);

  /* Even when it is 0: the next process must not see the one of the last. */
  cpu_set_fs_base(next->fs_base);
  if(prev)
    context_switch(&prev->saved_rsp, next->saved_rsp);
  else
    context_switch_first(next->saved_rsp);

  cpu_enable_interrupts();
}
