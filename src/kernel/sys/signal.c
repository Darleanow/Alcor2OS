/**
 * @file src/kernel/sys/signal.c
 * @brief POSIX signal system calls and delivery mechanism.
 *
 * Implements rt_sigaction, rt_sigprocmask, rt_sigreturn, kill, and the
 * signal delivery hook called from the syscall return path.
 *
 * Signal delivery flow:
 *   1. A signal is marked pending via proc_signal() (e.g. from kill or
 *      proc_exit SIGCHLD).
 *   2. On each syscall return, proc_check_signals() inspects pending &
 *      ~masked for the current process.
 *   3. If a deliverable signal exists and has a user handler, a
 *      sig_ucontext_t is pushed below the red zone on the user stack and
 *      the syscall frame is redirected to the handler.
 *   4. The handler runs, then calls sa_restorer which executes
 *      syscall(SYS_RT_SIGRETURN).
 *   5. sys_rt_sigreturn restores all registers from sig_ucontext_t and
 *      resumes the interrupted code.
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

/* A mask holds signal N in bit N - 1, as in the C library. */
static u64 sig_bit(int signum)
{
  return 1ULL << (signum - 1);
}

/**
 * @brief Return true if the default action for a signal is to ignore it.
 */
static int sig_default_ignore(int signum)
{
  switch(signum) {
  case SIGCHLD:
  case SIGURG:
  case SIGWINCH:
  case SIGCONT:
    return 1;
  default:
    return 0;
  }
}

/* Syscall implementations. */

/**
 * @brief Register or query a signal action.
 *
 * Syscall 13: rt_sigaction(signum, act, oldact, sigsetsize)
 *
 * @param signum     Signal number.
 * @param act        New action (user pointer to k_sigaction_t, may be NULL).
 * @param oldact     Old action output (user pointer, may be NULL).
 * @param sigsetsize Size of signal set (must be 8).
 * @return 0 on success, negative errno on error.
 */
kern_err_t sys_rt_sigaction(
    u64 signum, u64 act, u64 oldact, u64 sigsetsize, u64 a5, u64 a6
)
{
  (void)a5;
  (void)a6;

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
 *
 * @param how        SIG_BLOCK, SIG_UNBLOCK, or SIG_SETMASK.
 * @param set        New mask (user pointer to u64, may be NULL).
 * @param oldset     Old mask output (user pointer, may be NULL).
 * @param sigsetsize Size of signal set (must be 8).
 * @return 0 on success, negative errno on error.
 */
kern_err_t sys_rt_sigprocmask(
    u64 how, u64 set, u64 oldset, u64 sigsetsize, u64 a5, u64 a6
)
{
  (void)a5;
  (void)a6;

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

/**
 * @brief Return from a signal handler by restoring saved register context.
 *
 * Syscall 15: rt_sigreturn()
 *
 * On entry, frame->rsp is the user RSP at the time the sigreturn syscall
 * was issued, which points to the sig_ucontext_t pushed by
 * proc_check_signals when the signal was delivered.
 *
 * @return Original rax (syscall return value interrupted by signal).
 */
kern_err_t sys_rt_sigreturn(u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;

  syscall_frame_t *frame = syscall_get_current_frame();
  if(!frame)
    return -EINVAL;

  /* frame->rsp is user RSP at sigreturn call time = &sig_ucontext_t */
  const sig_ucontext_t *ctx = (const sig_ucontext_t *)frame->rsp;
  if(!user_range_ok((u64)ctx, sizeof(sig_ucontext_t)))
    return -EFAULT;

  /* SYSRET would fault in the kernel on a non-canonical address. */
  if(ctx->rip >= USER_SPACE_END)
    return -EFAULT;

  /* Restore all general-purpose registers */
  frame->r15    = ctx->r15;
  frame->r14    = ctx->r14;
  frame->r13    = ctx->r13;
  frame->r12    = ctx->r12;
  frame->r11    = ctx->r11;
  frame->r10    = ctx->r10;
  frame->r9     = ctx->r9;
  frame->r8     = ctx->r8;
  frame->rbp    = ctx->rbp;
  frame->rdi    = ctx->rdi;
  frame->rsi    = ctx->rsi;
  frame->rdx    = ctx->rdx;
  frame->rcx    = ctx->rcx;
  frame->rbx    = ctx->rbx;
  frame->rax    = ctx->rax;
  frame->rip    = ctx->rip;
  frame->rflags = (ctx->rflags & RFLAGS_USER) | RFLAGS_IF;
  frame->rsp    = ctx->rsp;

  /* Restore signal mask */
  proc_t *p = proc_current();
  if(p)
    p->sig_mask = ctx->sig_mask;

  /* Return ctx->rax - syscall_dispatch stores it back into frame->rax */
  return (kern_err_t)ctx->rax;
}

/**
 * @brief Send a signal to a process.
 *
 * Syscall 62: kill(pid, sig)
 *
 * @param pid Target PID (-1 = all processes, not fully implemented).
 * @param sig Signal number (0 = existence check only).
 * @return 0 on success, negative errno on error.
 */
kern_err_t sys_kill(u64 pid, u64 sig, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;

  if(sig >= NSIG)
    return -EINVAL;

  if((i64)pid == -1) {
    /* Broadcast: not fully implemented; succeed silently */
    return 0;
  }

  const proc_t *target = proc_get((u64)pid);
  if(!target)
    return -ESRCH;

  if(sig == 0)
    return 0; /* Existence check */

  proc_signal((u64)pid, (int)sig);
  return 0;
}

/* Thread IDs index the same task table as process IDs. */
kern_err_t sys_tkill(u64 tid, u64 sig, u64 a3, u64 a4, u64 a5, u64 a6)
{
  return sys_kill(tid, sig, a3, a4, a5, a6);
}

/* Require membership in the specified thread group. */
kern_err_t sys_tgkill(u64 tgid, u64 tid, u64 sig, u64 a4, u64 a5, u64 a6)
{
  proc_t *target = proc_get(tid);
  if(!target || proc_leader(target)->pid != tgid)
    return -ESRCH;
  return sys_kill(tid, sig, 0, a4, a5, a6);
}

/* There is no alternate stack: @p ss is ignored and reported as disabled. */
kern_err_t sys_sigaltstack(u64 ss, u64 old_ss, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)ss;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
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
  for(int i = 1; i < NSIG; i++) {
    if(!(p->sig_pending & ~p->sig_mask & sig_bit(i)))
      continue;
    u64 handler = proc_leader(p)->sig_actions[i].sa_handler;
    if(handler != SIG_IGN && (handler != SIG_DFL || !sig_default_ignore(i)))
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

/* User stack given to the handler, from the new RSP up: the sa_restorer address
 * it returns to, then the sig_ucontext_t read by rt_sigreturn. */
void proc_check_signals(void *frame)
{
  proc_t *p = proc_current();
  if(!p)
    return;

  syscall_frame_t *syscall_frame = (syscall_frame_t *)frame;
  bool             restart       = syscall_frame->rax == (u64)-ERESTART;

  int              signum = next_signal(p);
  if(!signum) {
    if(restart)
      run_syscall_again(p, syscall_frame);
    return;
  }

  p->sig_pending &= ~sig_bit(signum);
  k_sigaction_t *act = &proc_leader(p)->sig_actions[signum];
  if(act->sa_handler == SIG_DFL)
    proc_exit_group(-(i64)signum);

  /* SIGKILL / SIGSTOP cannot be caught */
  if(signum == SIGKILL || signum == SIGSTOP)
    proc_exit_group(-(i64)signum);

  if(restart && (act->sa_flags & SA_RESTART))
    run_syscall_again(p, syscall_frame);
  else if(restart)
    syscall_frame->rax = (u64)-EINTR;

  /* Deliver to user handler: build signal frame on user stack. */

  /*
   * Stack layout we construct (addresses decrease downward):
   *
   *   syscall_frame->rsp (original user RSP)
   *     - 128        red zone (ABI requirement)
   *     - sizeof(sig_ucontext_t)  aligned down to 16
   *     - 8          sa_restorer address  <- new RSP
   */
  u64 user_rsp = syscall_frame->rsp;
  user_rsp -= 128; /* skip System V x86-64 red zone */
  user_rsp -= sizeof(sig_ucontext_t);
  user_rsp &= ~0xFULL; /* 16-byte align */

  sig_ucontext_t *ctx = (sig_ucontext_t *)user_rsp;

  /* Need space for the context plus the 8-byte return address below it */
  if(!user_range_writable((user_rsp - 8), sizeof(sig_ucontext_t) + 8))
    return;

  /* Save all current registers into the user-space context */
  ctx->r15      = syscall_frame->r15;
  ctx->r14      = syscall_frame->r14;
  ctx->r13      = syscall_frame->r13;
  ctx->r12      = syscall_frame->r12;
  ctx->r11      = syscall_frame->r11;
  ctx->r10      = syscall_frame->r10;
  ctx->r9       = syscall_frame->r9;
  ctx->r8       = syscall_frame->r8;
  ctx->rbp      = syscall_frame->rbp;
  ctx->rdi      = syscall_frame->rdi;
  ctx->rsi      = syscall_frame->rsi;
  ctx->rdx      = syscall_frame->rdx;
  ctx->rcx      = syscall_frame->rcx;
  ctx->rbx      = syscall_frame->rbx;
  ctx->rax      = syscall_frame->rax; /* already set to syscall return value */
  ctx->rip      = syscall_frame->rip;
  ctx->rflags   = syscall_frame->rflags;
  ctx->rsp      = syscall_frame->rsp;
  ctx->sig_mask = p->sig_mask;
  ctx->signum   = (u32)signum;
  ctx->_pad     = 0;

  /* Push sa_restorer as return address beneath the context */
  user_rsp -= 8;
  *(u64 *)user_rsp = act->sa_restorer;

  /* Update signal mask for handler execution */
  if(!(act->sa_flags & SA_NODEFER))
    p->sig_mask |= sig_bit(signum);
  p->sig_mask |= act->sa_mask;

  /* SA_RESETHAND: revert to SIG_DFL after one delivery */
  if(act->sa_flags & SA_RESETHAND)
    act->sa_handler = SIG_DFL;

  /* Redirect the syscall return to the signal handler */
  syscall_frame->rip    = act->sa_handler; /* jump to handler */
  syscall_frame->rdi    = (u64)signum;     /* arg1: signal number */
  syscall_frame->rsi    = 0;               /* arg2: siginfo_t* (NULL) */
  syscall_frame->rdx    = (u64)ctx;        /* arg3: ucontext_t* */
  syscall_frame->rsp    = user_rsp;        /* new user stack */
  syscall_frame->rflags = 0x202;           /* IF=1, reserved bit */
}
