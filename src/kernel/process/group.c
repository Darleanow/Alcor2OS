/**
 * @file src/kernel/process/group.c
 * @brief Process groups and sessions.
 */

#include <alcor2/errno.h>
#include <alcor2/proc/signal.h>

#include "internal.h"

/** @brief Whether @p p is a process: not a thread, nor a part of the kernel. */
static bool is_process(const proc_t *p)
{
  return p->state != PROC_STATE_FREE && !p->leader && p->pgid;
}

void proc_signal_broadcast(int signum)
{
  for(int i = 0; i < PROC_MAX; i++)
    if(is_process(&proc_table[i]))
      proc_signal(proc_table[i].pid, signum);
}

i64 proc_signal_group(u64 pgid, int signum)
{
  i64 ret = -ESRCH;
  for(int i = 0; i < PROC_MAX; i++) {
    if(!is_process(&proc_table[i]) || proc_table[i].pgid != pgid)
      continue;
    proc_signal(proc_table[i].pid, signum);
    ret = 0;
  }
  return ret;
}

u64 proc_group_session(u64 pgid)
{
  for(int i = 0; i < PROC_MAX; i++)
    if(is_process(&proc_table[i]) && proc_table[i].pgid == pgid)
      return proc_table[i].sid;
  return 0;
}

i64 proc_set_group(u64 pid, u64 pgid)
{
  proc_t *self = proc_leader(current_proc);
  proc_t *p    = pid ? proc_get(pid) : self;
  if(!p || !is_process(p) || (p != self && p->parent_pid != self->pid))
    return -ESRCH;
  if(pgid == 0)
    pgid = p->pid;
  if(p->sid == p->pid || p->sid != self->sid)
    return -EPERM;
  if(pgid != p->pid && proc_group_session(pgid) != self->sid)
    return -EPERM;
  p->pgid = pgid;
  return 0;
}

i64 proc_new_session(void)
{
  proc_t *self = proc_leader(current_proc);
  if(proc_group_session(self->pid))
    return -EPERM;
  self->pgid = self->pid;
  self->sid  = self->pid;
  return (i64)self->pid;
}
