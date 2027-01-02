/**
 * @file src/kernel/sys/signal.c
 * @brief Signals: the syscalls, and their delivery when a syscall returns.
 */

#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>
#include <alcor2/sys/syscall.h>
#include <alcor2/sys/user.h>

/* Flags that a handler may change, the others stay under kernel control. */
#define RFLAGS_USER 0xDD5u
#define RFLAGS_IF   0x202u /* and the bit that is always set */

/* A function can use this much below its stack pointer. */
#define RED_ZONE 128

/* A mask holds signal N in bit N - 1, as in the C library. */
static u64 sig_bit(int signum)
{
  return 1ULL << (signum - 1);
}

/** @brief Whether a process ignores a signal that it has no handler for. */
static bool default_is_ignore(u64 pid, int signum)
{
  if(pid == INIT_PID)
    return true;
  switch(signum) {
  case SIGCHLD:
  case SIGURG:
  case SIGWINCH:
  case SIGCONT:
    return true;
  default:
    return false;
  }
}

/* Syscall implementations. */

/**
 * @brief Register or query a signal action.
 *
 * Syscall 13: rt_sigaction(signum, act, oldact, sigsetsize)
 */
kern_err_t
    sys_rt_sigaction(u64 signum, u64 act, u64 oldact, u64 sigsetsize, u64, u64)
{
  if(sigsetsize != 8)
    return -EINVAL;
  if(signum == 0 || signum >= NSIG)
    return -EINVAL;
  if(signum == SIGKILL || signum == SIGSTOP)
    return -EINVAL;

  proc_t *p = proc_current();
  if(!p)
    return -ESRCH;

  if(oldact) {
    if(!user_range_writable(oldact, sizeof(k_sigaction_t)))
      return -EFAULT;
    kmemcpy(
        (void *)oldact, &proc_leader(p)->sig_actions[signum],
        sizeof(k_sigaction_t)
    );
  }

  if(act) {
    if(!user_range_ok(act, sizeof(k_sigaction_t)))
      return -EFAULT;
    kmemcpy(
        &proc_leader(p)->sig_actions[signum], (const void *)act,
        sizeof(k_sigaction_t)
    );
  }

  return 0;
}

/**
 * @brief Examine and change the blocked signal mask.
 *
 * Syscall 14: rt_sigprocmask(how, set, oldset, sigsetsize)
 */
kern_err_t
    sys_rt_sigprocmask(u64 how, u64 set, u64 oldset, u64 sigsetsize, u64, u64)
{
  if(sigsetsize != 8)
    return -EINVAL;

  proc_t *p = proc_current();
  if(!p)
    return -ESRCH;

  if(oldset) {
    if(!user_range_writable(oldset, sizeof(u64)))
      return -EFAULT;
    *(u64 *)oldset = p->sig_mask;
  }

  if(set) {
    if(!user_range_ok(set, sizeof(u64)))
      return -EFAULT;

    u64 new_mask = *(u64 *)set;
    /* SIGKILL and SIGSTOP cannot be blocked */
    new_mask &= ~(sig_bit(SIGKILL) | sig_bit(SIGSTOP));

    switch((int)how) {
    case SIG_BLOCK:
      p->sig_mask |= new_mask;
      break;
    case SIG_UNBLOCK:
      p->sig_mask &= ~new_mask;
      break;
    case SIG_SETMASK:
      p->sig_mask = new_mask;
      break;
    default:
      return -EINVAL;
    }
  }

  return 0;
}

/** @brief End a signal handler: the stack points to the sig_context_t. */
kern_err_t sys_rt_sigreturn(u64, u64, u64, u64, u64, u64)
{
  proc_t          *p     = proc_current();
  syscall_frame_t *frame = syscall_get_current_frame();
  if(!frame)
    return -EINVAL;

  const sig_context_t *ctx = (const sig_context_t *)frame->rsp;
  if(!user_range_ok((u64)ctx, sizeof(*ctx)))
    return -EFAULT;
  /* SYSRET would fault in the kernel on a non-canonical address. */
  if(ctx->regs.rip >= USER_SPACE_END)
    return -EFAULT;

  kmemcpy(&p->fpu, &ctx->fpu, sizeof(p->fpu));
  fpu_state_sanitize(&p->fpu);
  fpu_restore(&p->fpu);
  p->sig_mask   = ctx->sig_mask;
  *frame        = ctx->regs;
  frame->rflags = (frame->rflags & RFLAGS_USER) | RFLAGS_IF;
  return (kern_err_t)frame->rax; /* the dispatcher writes it to rax */
}

/** @brief Send a signal to a process or a thread, 0 only checks it exists. */
static i64 signal_one(u64 pid, int signum)
{
  proc_t *p = proc_get(pid);
  if(!p || !proc_leader(p)->pgid) /* the threads of the kernel have no group */
    return -ESRCH;
  proc_signal(pid, signum);
  return 0;
}

/**
 * @brief Send a signal to a process, a group or everyone.
 *
 * Syscall 62: kill(pid, sig)
 */
kern_err_t sys_kill(u64 pid, u64 sig, u64, u64, u64, u64)
{
  if(sig >= NSIG)
    return -EINVAL;

  i64 target = (i64)pid;
  if(target == -1) {
    proc_signal_broadcast((int)sig);
    return 0;
  }
  if(target <= 0)
    return proc_signal_group(
        target ? (u64)-target : proc_leader(proc_current())->pgid, (int)sig
    );
  return signal_one(pid, (int)sig);
}

/* Thread IDs index the same task table as process IDs. */
kern_err_t sys_tkill(u64 tid, u64 sig, u64, u64, u64, u64)
{
  return sig < NSIG ? signal_one(tid, (int)sig) : -EINVAL;
}

/* Require membership in the specified thread group. */
kern_err_t sys_tgkill(u64 tgid, u64 tid, u64 sig, u64, u64, u64)
{
  proc_t *target = proc_get(tid);
  if(!target || proc_leader(target)->pid != tgid)
    return -ESRCH;
  return sys_tkill(tid, sig, 0, 0, 0, 0);
}

/* There is no alternate stack: @p ss is ignored and reported as disabled. */
kern_err_t sys_sigaltstack(u64, u64 old_ss, u64, u64, u64, u64)
{
  const u64 disabled[] = {0, 2, 0}; /* ss_sp, SS_DISABLE, ss_size */
  return old_ss ? copy_to_user(old_ss, disabled, sizeof(disabled)) : 0;
}

/* Signal delivery helpers. */

void proc_signal(u64 pid, int signum)
{
  if(signum <= 0 || signum >= NSIG)
    return;

  proc_t *p = proc_get(pid);
  if(!p || p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE)
    return;

  p->sig_pending |= sig_bit(signum);

  /* Unblock a sleeping process so it can handle the signal */
  if(p->state == PROC_STATE_BLOCKED)
    p->state = PROC_STATE_READY;
}

/**
 * @brief Lowest pending signal that is not blocked, 0 if none.
 *
 * Forgets the ignored ones.
 */
static int next_signal(proc_t *p)
{
  const proc_t *leader = proc_leader(p);
  for(int i = 1; i < NSIG; i++) {
    if(!(p->sig_pending & ~p->sig_mask & sig_bit(i)))
      continue;
    u64 handler = leader->sig_actions[i].sa_handler;
    if(handler != SIG_IGN &&
       (handler != SIG_DFL || !default_is_ignore(leader->pid, i)))
      return i;
    p->sig_pending &= ~sig_bit(i);
  }
  return 0;
}

bool proc_has_signal(proc_t *p)
{
  return p->sig_pending && next_signal(p) != 0;
}

int proc_fatal_signal(proc_t *p)
{
  int signum = p->sig_pending ? next_signal(p) : 0;
  return signum && proc_leader(p)->sig_actions[signum].sa_handler == SIG_DFL
             ? signum
             : 0;
}

/** @brief Return to the SYSCALL instruction instead of after it. */
static void run_syscall_again(const proc_t *p, syscall_frame_t *frame)
{
  frame->rip -= 2;
  frame->rax = p->syscall_number;
}

/**
 * @brief Run a handler at the end of the syscall.
 *
 * It returns to sa_restorer, that calls rt_sigreturn.
 */
static void enter_handler(
    proc_t *p, syscall_frame_t *frame, int signum, k_sigaction_t *act
)
{
  u64 stack = frame->rsp - RED_ZONE - sizeof(sig_context_t);
  stack &= ~(u64)(_Alignof(sig_context_t) - 1);
  sig_context_t *ctx         = (sig_context_t *)stack;
  u64           *return_slot = (u64 *)stack - 1;
  if(!user_range_writable((u64)return_slot, sizeof(u64) + sizeof(*ctx)))
    proc_exit_group(-SIGSEGV);

  fpu_save(&p->fpu);
  kmemcpy(&ctx->fpu, &p->fpu, sizeof(ctx->fpu));
  ctx->regs     = *frame;
  ctx->sig_mask = p->sig_mask;
  *return_slot  = act->sa_restorer;

  frame->rip    = act->sa_handler;
  frame->rdi    = (u64)signum;
  frame->rsi    = 0; /* no siginfo_t */
  frame->rdx    = 0; /* no ucontext_t */
  frame->rsp    = (u64)return_slot;
  frame->rflags = RFLAGS_IF;

  p->sig_mask |= act->sa_mask;
  if(!(act->sa_flags & SA_NODEFER))
    p->sig_mask |= sig_bit(signum);
  if(act->sa_flags & SA_RESETHAND)
    act->sa_handler = SIG_DFL;
}

void proc_check_signals(syscall_frame_t *frame)
{
  proc_t *p = proc_current();
  if(!p)
    return;

  bool restart = frame->rax == (u64)-ERESTART;
  int  signum  = next_signal(p);
  if(!signum) {
    if(restart)
      run_syscall_again(p, frame);
    return;
  }

  p->sig_pending &= ~sig_bit(signum);
  k_sigaction_t *act = &proc_leader(p)->sig_actions[signum];
  if(act->sa_handler == SIG_DFL)
    proc_exit_group(-(i64)signum);

  if(restart && (act->sa_flags & SA_RESTART))
    run_syscall_again(p, frame);
  else if(restart)
    frame->rax = (u64)-EINTR;
  enter_handler(p, frame, signum, act);
}
