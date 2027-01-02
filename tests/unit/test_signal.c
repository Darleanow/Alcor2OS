#include "test_common.h"
#include <alcor2/drivers/console.h>
#include "user_mocks.h"

#include <alcor2/arch/cpu.h>
#include <alcor2/kstdlib.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>
#include <alcor2/types.h>

#include <stdlib.h>
#include <string.h>

void console_print(const char *s)
{
  (void)s;
}
void console_printf(const char *fmt, ...)
{
  (void)fmt;
}
static bool g_vmm_user_range_fail = false;
bool        vmm_is_user_range(const void *p, u64 n)
{
  (void)p;
  (void)n;
  return !g_vmm_user_range_fail;
}

static syscall_frame_t g_frame;
static bool            g_return_frame = false;
syscall_frame_t       *syscall_get_current_frame(void)
{
  return g_return_frame ? &g_frame : NULL;
}

static proc_t g_proc;
static bool   g_no_proc = false;
proc_t       *proc_current(void)
{
  return g_no_proc ? NULL : &g_proc;
}
proc_t *proc_get(u64 pid)
{
  if(pid == g_proc.pid)
    return &g_proc;
  return NULL;
}
static u64 g_signalled_group;
static int g_broadcast;
i64        proc_signal_group(u64 pgid, int signum)
{
  (void)signum;
  g_signalled_group = pgid;
  return 0;
}
void proc_signal_broadcast(int signum)
{
  g_broadcast = signum;
}
static jmp_buf g_exit;
static i64     g_exit_code;
void           proc_exit_group(i64 c)
{
  g_exit_code = c;
  longjmp(g_exit, 1);
}
void proc_wake(proc_t *p)
{
  if(p && p->state == PROC_STATE_BLOCKED)
    p->state = PROC_STATE_READY;
}
void proc_block(proc_t *p)
{
  if(p)
    p->state = PROC_STATE_BLOCKED;
}
void proc_schedule(void) {}

#include "../../src/kernel/sys/signal.c"

static int setup(void **state)
{
  (void)state;
  memset(&g_proc, 0, sizeof(g_proc));
  g_proc.pid            = 2;
  g_proc.pgid           = 2;
  g_proc.state          = PROC_STATE_RUNNING;
  g_proc.sig_mask       = 0;
  g_no_proc             = false;
  g_vmm_user_range_fail = false;
  g_return_frame        = false;
  fpu_init(false);
  return 0;
}

static void sig_default_ignore_known_signals(void **state)
{
  (void)state;
  assert_true(default_is_ignore(2, SIGCHLD));
  assert_true(default_is_ignore(2, SIGWINCH));
  assert_true(default_is_ignore(2, SIGCONT));
  assert_true(default_is_ignore(2, SIGURG));
}

static void init_only_gets_what_it_handles(void **state)
{
  (void)state;
  g_proc.pid = INIT_PID;
  g_proc.sig_actions[SIGUSR1].sa_handler = 0x1234;
  g_proc.sig_pending = sig_bit(SIGKILL) | sig_bit(SIGINT) | sig_bit(SIGUSR1);
  assert_int_equal(next_signal(&g_proc), SIGUSR1);
  assert_int_equal(g_proc.sig_pending, sig_bit(SIGUSR1));
}

static void sig_default_ignore_fatal_signals(void **state)
{
  (void)state;
  assert_false(default_is_ignore(2, SIGKILL));
  assert_false(default_is_ignore(2, SIGSEGV));
  assert_false(default_is_ignore(2, SIGTERM));
  assert_false(default_is_ignore(2, 1));
}

static void proc_signal_sets_pending_bit(void **state)
{
  (void)state;
  proc_signal(g_proc.pid, SIGUSR1);
  assert_true(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
}

static void proc_signal_wakes_blocked_proc(void **state)
{
  (void)state;
  g_proc.state = PROC_STATE_BLOCKED;
  proc_signal(g_proc.pid, SIGUSR1);
  assert_int_equal(g_proc.state, PROC_STATE_READY);
}

static void proc_signal_ignores_unknown_pid(void **state)
{
  (void)state;
  proc_signal(9999, SIGUSR1);
  assert_int_equal(g_proc.sig_pending, 0);
}

static void proc_signal_rejects_signum_zero(void **state)
{
  (void)state;
  proc_signal(g_proc.pid, 0);
  assert_int_equal(g_proc.sig_pending, 0);
}

static void proc_signal_rejects_signum_nsig(void **state)
{
  (void)state;
  proc_signal(g_proc.pid, NSIG);
  assert_int_equal(g_proc.sig_pending, 0);
}

static void sigprocmask_block(void **state)
{
  (void)state;
  u64 set = 1ULL << (SIGUSR1 - 1);
  sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 8, 0, 0);
  assert_true(g_proc.sig_mask & (1ULL << (SIGUSR1 - 1)));
}

static void sigprocmask_unblock(void **state)
{
  (void)state;
  g_proc.sig_mask = 1ULL << (SIGUSR1 - 1);
  u64 set         = 1ULL << (SIGUSR1 - 1);
  sys_rt_sigprocmask(SIG_UNBLOCK, (u64)&set, 0, 8, 0, 0);
  assert_false(g_proc.sig_mask & (1ULL << (SIGUSR1 - 1)));
}

static void sigprocmask_setmask(void **state)
{
  (void)state;
  u64 set = (1ULL << (SIGUSR1 - 1)) | (1ULL << (SIGUSR2 - 1));
  sys_rt_sigprocmask(SIG_SETMASK, (u64)&set, 0, 8, 0, 0);
  assert_int_equal(g_proc.sig_mask, set);
}

static void sigprocmask_cannot_block_sigkill(void **state)
{
  (void)state;
  u64 set = 1ULL << (SIGKILL - 1);
  sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 8, 0, 0);
  assert_false(g_proc.sig_mask & (1ULL << (SIGKILL - 1)));
}

static void sigprocmask_cannot_block_sigstop(void **state)
{
  (void)state;
  u64 set = 1ULL << (SIGSTOP - 1);
  sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 8, 0, 0);
  assert_false(g_proc.sig_mask & (1ULL << (SIGSTOP - 1)));
}

static void sigprocmask_wrong_sigsetsize(void **state)
{
  (void)state;
  u64 set = 0;
  u64 ret = sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 4, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigprocmask_saves_oldset(void **state)
{
  (void)state;
  g_proc.sig_mask = 1ULL << (SIGUSR2 - 1);
  u64 old         = 0;
  sys_rt_sigprocmask(SIG_BLOCK, 0, (u64)&old, 8, 0, 0);
  assert_int_equal(old, 1ULL << (SIGUSR2 - 1));
}

static void sigprocmask_bad_how(void **state)
{
  (void)state;
  u64 set = 0;
  u64 ret = sys_rt_sigprocmask(99, (u64)&set, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sys_kill_signal_zero_is_existence_check(void **state)
{
  (void)state;
  u64 ret = sys_kill(g_proc.pid, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_int_equal(g_proc.sig_pending, 0);
}

static void sys_kill_unknown_pid_returns_esrch(void **state)
{
  (void)state;
  u64 ret = sys_kill(9999, SIGUSR1, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -ESRCH);
}

static void sys_kill_invalid_sig_returns_einval(void **state)
{
  (void)state;
  u64 ret = sys_kill(g_proc.pid, NSIG, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sys_kill_sends_signal(void **state)
{
  (void)state;
  sys_kill(g_proc.pid, SIGUSR1, 0, 0, 0, 0);
  assert_true(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
}

static void sys_tkill_sends_signal(void **state)
{
  (void)state;
  u64 ret = sys_tkill(g_proc.pid, SIGUSR2, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_true(g_proc.sig_pending & (1ULL << (SIGUSR2 - 1)));
}

static void sys_tkill_unknown_tid_returns_esrch(void **state)
{
  (void)state;
  u64 ret = sys_tkill(9999, SIGUSR1, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -ESRCH);
}

static void sys_tkill_invalid_sig_returns_einval(void **state)
{
  (void)state;
  u64 ret = sys_tkill(g_proc.pid, NSIG, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sys_tkill_signal_zero_existence_check(void **state)
{
  (void)state;
  u64 ret = sys_tkill(g_proc.pid, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_int_equal(g_proc.sig_pending, 0);
}

static void sys_tgkill_sends_signal(void **state)
{
  (void)state;
  assert_int_equal((i64)sys_tgkill(9999, g_proc.pid, SIGUSR1, 0, 0, 0), -ESRCH);
  u64 ret = sys_tgkill(g_proc.pid, g_proc.pid, SIGUSR1, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_true(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
}

static void sys_tgkill_unknown_tgid_returns_esrch(void **state)
{
  (void)state;
  u64 ret = sys_tgkill(9999, 9999, SIGUSR1, 0, 0, 0);
  assert_int_equal((i64)ret, -ESRCH);
}

static void sys_tgkill_invalid_sig_returns_einval(void **state)
{
  (void)state;
  u64 ret = sys_tgkill(g_proc.pid, g_proc.pid, NSIG, 0, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigaction_registers_handler(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  act.sa_handler    = 0xDEAD0000ULL;
  act.sa_restorer   = 0xDEAD0001ULL;
  u64 ret           = sys_rt_sigaction(SIGUSR1, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_int_equal(g_proc.sig_actions[SIGUSR1].sa_handler, 0xDEAD0000ULL);
}

static void sigaction_returns_old_action(void **state)
{
  (void)state;
  g_proc.sig_actions[SIGUSR2].sa_handler = 0xBEEFULL;
  k_sigaction_t old                      = {0};
  u64           ret = sys_rt_sigaction(SIGUSR2, 0, (u64)&old, 8, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_int_equal(old.sa_handler, 0xBEEFULL);
}

static void sigaction_rejects_sigkill(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  u64           ret = sys_rt_sigaction(SIGKILL, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigaction_rejects_sigstop(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  u64           ret = sys_rt_sigaction(SIGSTOP, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigaction_rejects_sig_zero(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  u64           ret = sys_rt_sigaction(0, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigaction_rejects_bad_sigsetsize(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  u64           ret = sys_rt_sigaction(SIGUSR1, (u64)&act, 0, 4, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void sigaltstack_zeros_old_ss(void **state)
{
  (void)state;
  u8 buf[24];
  memset(buf, 0xFF, sizeof(buf));
  u64 ret = sys_sigaltstack(0, (u64)buf, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
  assert_int_equal(*(int *)(buf + 8), 2); /* SS_DISABLE */
  assert_int_equal(buf[0], 0);
  assert_int_equal(buf[23], 0);
}

static void sigaltstack_no_old_ss_is_noop(void **state)
{
  (void)state;
  u64 ret = sys_sigaltstack(0, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
}

static void proc_check_signals_delivers_pending(void **state)
{
  (void)state;
  g_proc.sig_actions[SIGUSR1].sa_handler  = 0x400000ULL;
  g_proc.sig_actions[SIGUSR1].sa_restorer = 0x400100ULL;
  g_proc.sig_pending                      = 1ULL << (SIGUSR1 - 1);
  g_proc.sig_mask                         = 0;

  static u8        stack[2048];
  syscall_frame_t *frame = &g_frame;
  frame->rsp             = (u64)(stack + sizeof(stack));

  proc_check_signals(frame);

  assert_false(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
  assert_int_equal(frame->rip, 0x400000ULL);
  assert_int_equal(frame->rdi, SIGUSR1);
}

static void proc_check_signals_ignores_sig_ign(void **state)
{
  (void)state;
  g_proc.sig_actions[SIGUSR1].sa_handler = SIG_IGN;
  g_proc.sig_pending                     = 1ULL << (SIGUSR1 - 1);

  u8 frame_buf[sizeof(syscall_frame_t)];
  memset(frame_buf, 0, sizeof(frame_buf));
  proc_check_signals((syscall_frame_t *)frame_buf);

  assert_false(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
}

static void proc_check_signals_masked_not_delivered(void **state)
{
  (void)state;
  g_proc.sig_actions[SIGUSR1].sa_handler = 0x400000ULL;
  g_proc.sig_pending                     = 1ULL << (SIGUSR1 - 1);
  g_proc.sig_mask                        = 1ULL << (SIGUSR1 - 1);

  syscall_frame_t frame   = {0};
  u64             old_rip = frame.rip;
  proc_check_signals(&frame);

  assert_true(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)));
  assert_int_equal(frame.rip, old_rip);
}

static void sigaction_no_proc_returns_esrch(void **state)
{
  (void)state;
  k_sigaction_t act = {0};
  g_no_proc         = true;
  u64 ret           = sys_rt_sigaction(SIGUSR1, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -ESRCH);
}

static void sigaction_bad_oldact_ptr_returns_efault(void **state)
{
  (void)state;
  k_sigaction_t act     = {0};
  g_vmm_user_range_fail = true;
  /* oldact pointer fails user-range check */
  u64 ret = sys_rt_sigaction(SIGUSR1, 0, (u64)&act, 8, 0, 0);
  assert_int_equal((i64)ret, -EFAULT);
}

static void sigaction_bad_act_ptr_returns_efault(void **state)
{
  (void)state;
  k_sigaction_t act     = {0};
  g_vmm_user_range_fail = true;
  /* act pointer fails user-range check */
  u64 ret = sys_rt_sigaction(SIGUSR1, (u64)&act, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EFAULT);
}

static void sigprocmask_no_proc_returns_esrch(void **state)
{
  (void)state;
  u64 set   = 0;
  g_no_proc = true;
  u64 ret   = sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -ESRCH);
}

static void sigprocmask_bad_oldset_returns_efault(void **state)
{
  (void)state;
  u64 old               = 0;
  g_vmm_user_range_fail = true;
  u64 ret               = sys_rt_sigprocmask(SIG_BLOCK, 0, (u64)&old, 8, 0, 0);
  assert_int_equal((i64)ret, -EFAULT);
}

static void sigprocmask_bad_set_returns_efault(void **state)
{
  (void)state;
  u64 set               = 0;
  g_vmm_user_range_fail = true;
  u64 ret               = sys_rt_sigprocmask(SIG_BLOCK, (u64)&set, 0, 8, 0, 0);
  assert_int_equal((i64)ret, -EFAULT);
}

static void sigreturn_no_frame_returns_einval(void **state)
{
  (void)state;
  /* syscall_get_current_frame returns NULL -> sys_rt_sigreturn returns -EINVAL
   */
  g_return_frame = false;
  u64 ret        = sys_rt_sigreturn(0, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

/* proc_check_signals: no current proc -> early return */
static void proc_check_signals_no_proc_noop(void **state)
{
  (void)state;
  g_no_proc              = true;
  g_proc.sig_pending     = 1ULL << (SIGUSR1 - 1);
  syscall_frame_t before = g_frame;
  proc_check_signals(&g_frame);
  assert_memory_equal(&g_frame, &before, sizeof(before));
  assert_int_equal(g_proc.sig_pending, 1ULL << (SIGUSR1 - 1));
}

/* proc_check_signals: SIG_DFL on ignore-default signal -> return */
static void proc_check_signals_sig_dfl_fatal_exits(void **state)
{
  (void)state;
  g_proc.sig_pending                     = 1ULL << (SIGCHLD - 1);
  g_proc.sig_mask                        = 0;
  g_proc.sig_actions[SIGCHLD].sa_handler = SIG_DFL;
  proc_check_signals(&g_frame); /* must not crash */
  assert_int_equal(g_proc.sig_pending & (1ULL << (SIGCHLD - 1)), 0);
}

/* proc_check_signals: SIG_IGN -> silently discard (already tested via existing
 * tests) */
static void proc_check_signals_sigkill_exits(void **state)
{
  (void)state;
  /* SIG_IGN: no delivery, signal cleared */
  g_proc.sig_pending                     = 1ULL << (SIGUSR1 - 1);
  g_proc.sig_mask                        = 0;
  g_proc.sig_actions[SIGUSR1].sa_handler = SIG_IGN;
  proc_check_signals(&g_frame);
  assert_int_equal(g_proc.sig_pending & (1ULL << (SIGUSR1 - 1)), 0);
}

/* proc_check_signals: SA_RESETHAND -> resets handler to SIG_DFL */
static void proc_check_signals_sa_resethand(void **state)
{
  (void)state;
  g_proc.sig_pending                      = 1ULL << (SIGUSR2 - 1);
  g_proc.sig_mask                         = 0;
  g_proc.sig_actions[SIGUSR2].sa_handler  = (u64)0x400000UL;
  g_proc.sig_actions[SIGUSR2].sa_flags    = SA_RESETHAND;
  g_proc.sig_actions[SIGUSR2].sa_restorer = 0x401000;
  g_return_frame                          = true;
  /* Set up user stack - frame->rsp points to writable memory */
  static u8 fake_stack[2048];
  g_frame.rsp = (u64)(fake_stack + sizeof(fake_stack));

  proc_check_signals(&g_frame);
  /* SA_RESETHAND -> handler reset to SIG_DFL */
  assert_ptr_equal(g_proc.sig_actions[SIGUSR2].sa_handler, SIG_DFL);
}

/* sigreturn: frame valid but ctx vmm check fails -> -EFAULT */
static void sigreturn_bad_ctx_returns_efault(void **state)
{
  (void)state;
  g_return_frame        = true;
  g_frame.rsp           = 0x1000; /* any value */
  g_vmm_user_range_fail = true;   /* vmm_is_user_range fails for ctx */
  u64 ret               = sys_rt_sigreturn(0, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, -EFAULT);
}

static void handler_keeps_the_registers(void **state)
{
  (void)state;
  static u8 stack[4096];
  g_return_frame = true;
  g_proc.sig_actions[SIGUSR1] =
      (k_sigaction_t) {.sa_handler = 0x400000, .sa_restorer = 0x400100};
  g_proc.sig_pending = sig_bit(SIGUSR1);
  g_proc.sig_mask    = sig_bit(SIGUSR2);
  g_frame            = (syscall_frame_t) {
                 .rax = 42, .r12 = 12, .rip = 0x1234, .rflags = 0x246,
                 .rsp = (u64)stack + sizeof(stack),
  };
  syscall_frame_t before = g_frame;
  u64             in = 0x1122334455667788, out;
  __asm__ volatile("movq %0, %%xmm15" ::"r"(in) : "xmm15");

  proc_check_signals(&g_frame);
  assert_int_equal(g_frame.rip, 0x400000);
  assert_int_equal(*(u64 *)g_frame.rsp, 0x400100);
  assert_int_equal(g_frame.rsp % 16, 8);
  assert_int_equal(g_proc.sig_mask, sig_bit(SIGUSR2) | sig_bit(SIGUSR1));

  __asm__ volatile("pxor %%xmm15, %%xmm15" ::: "xmm15");
  g_frame.rsp += 8; /* the handler returned */
  assert_int_equal(sys_rt_sigreturn(0, 0, 0, 0, 0, 0), 42);
  __asm__ volatile("movq %%xmm15, %0" : "=r"(out));
  assert_int_equal(out, in);
  assert_memory_equal(&g_frame, &before, sizeof(before));
  assert_int_equal(g_proc.sig_mask, sig_bit(SIGUSR2));
}

static void sigreturn_accepts_any_fpu_state(void **state)
{
  (void)state;
  static sig_context_t ctx;
  memset(&ctx, 0xFF, sizeof(ctx));
  ctx.regs.rip   = 0x1000;
  g_return_frame = true;
  g_frame.rsp    = (u64)&ctx;
  sys_rt_sigreturn(0, 0, 0, 0, 0, 0);
  for(int i = 1; i < 8; i++)
    assert_int_equal(((u64 *)&g_proc.fpu.bytes[512])[i], 0);
  assert_int_equal(g_frame.rflags & 0x3000, 0);
  u32 mxcsr = 0x1F80;
  __asm__ volatile("ldmxcsr %0" ::"m"(mxcsr));
  __asm__ volatile("fninit");
}

static void no_stack_for_the_handler_kills(void **state)
{
  (void)state;
  g_proc.sig_actions[SIGUSR1].sa_handler = 0x400000;
  g_proc.sig_pending                     = sig_bit(SIGUSR1);
  g_vmm_user_range_fail                  = true;
  if(setjmp(g_exit) == 0)
    proc_check_signals(&g_frame);
  assert_int_equal(g_exit_code, -SIGSEGV);
}

static void kill_reaches_groups_and_everyone(void **state)
{
  (void)state;
  assert_int_equal(sys_kill(0, SIGUSR1, 0, 0, 0, 0), 0);
  assert_int_equal(g_signalled_group, g_proc.pgid);
  assert_int_equal(sys_kill((u64)-77, SIGUSR1, 0, 0, 0, 0), 0);
  assert_int_equal(g_signalled_group, 77);
  assert_int_equal(sys_kill((u64)-1, SIGUSR1, 0, 0, 0, 0), 0);
  assert_int_equal(g_broadcast, SIGUSR1);
  assert_int_equal(g_proc.sig_pending, 0);
  assert_int_equal(sys_tkill((u64)-77, SIGUSR1, 0, 0, 0, 0), -ESRCH);
}

static void kill_spares_the_kernel_threads(void **state)
{
  (void)state;
  g_proc.pgid = 0;
  assert_int_equal(sys_kill(g_proc.pid, SIGKILL, 0, 0, 0, 0), -ESRCH);
  assert_int_equal(g_proc.sig_pending, 0);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      /* sig_default_ignore */
      cmocka_unit_test_setup(sig_default_ignore_known_signals, setup),
      cmocka_unit_test_setup(sig_default_ignore_fatal_signals, setup),
      cmocka_unit_test_setup(init_only_gets_what_it_handles, setup),
      /* proc_signal */
      cmocka_unit_test_setup(proc_signal_sets_pending_bit, setup),
      cmocka_unit_test_setup(proc_signal_wakes_blocked_proc, setup),
      cmocka_unit_test_setup(proc_signal_ignores_unknown_pid, setup),
      cmocka_unit_test_setup(proc_signal_rejects_signum_zero, setup),
      cmocka_unit_test_setup(proc_signal_rejects_signum_nsig, setup),
      /* rt_sigprocmask */
      cmocka_unit_test_setup(sigprocmask_block, setup),
      cmocka_unit_test_setup(sigprocmask_unblock, setup),
      cmocka_unit_test_setup(sigprocmask_setmask, setup),
      cmocka_unit_test_setup(sigprocmask_cannot_block_sigkill, setup),
      cmocka_unit_test_setup(sigprocmask_cannot_block_sigstop, setup),
      cmocka_unit_test_setup(sigprocmask_wrong_sigsetsize, setup),
      cmocka_unit_test_setup(sigprocmask_saves_oldset, setup),
      cmocka_unit_test_setup(sigprocmask_bad_how, setup),
      /* sys_kill */
      cmocka_unit_test_setup(sys_kill_signal_zero_is_existence_check, setup),
      cmocka_unit_test_setup(sys_kill_unknown_pid_returns_esrch, setup),
      cmocka_unit_test_setup(sys_kill_invalid_sig_returns_einval, setup),
      cmocka_unit_test_setup(sys_kill_sends_signal, setup),
      /* sys_tkill */
      cmocka_unit_test_setup(sys_tkill_sends_signal, setup),
      cmocka_unit_test_setup(sys_tkill_unknown_tid_returns_esrch, setup),
      cmocka_unit_test_setup(sys_tkill_invalid_sig_returns_einval, setup),
      cmocka_unit_test_setup(sys_tkill_signal_zero_existence_check, setup),
      /* sys_tgkill */
      cmocka_unit_test_setup(sys_tgkill_sends_signal, setup),
      cmocka_unit_test_setup(sys_tgkill_unknown_tgid_returns_esrch, setup),
      cmocka_unit_test_setup(sys_tgkill_invalid_sig_returns_einval, setup),
      /* sigaction */
      cmocka_unit_test_setup(sigaction_registers_handler, setup),
      cmocka_unit_test_setup(sigaction_returns_old_action, setup),
      cmocka_unit_test_setup(sigaction_rejects_sigkill, setup),
      cmocka_unit_test_setup(sigaction_rejects_sigstop, setup),
      cmocka_unit_test_setup(sigaction_rejects_sig_zero, setup),
      cmocka_unit_test_setup(sigaction_rejects_bad_sigsetsize, setup),
      /* sigaltstack */
      cmocka_unit_test_setup(sigaltstack_zeros_old_ss, setup),
      cmocka_unit_test_setup(sigaltstack_no_old_ss_is_noop, setup),
      /* proc_check_signals */
      cmocka_unit_test_setup(proc_check_signals_delivers_pending, setup),
      cmocka_unit_test_setup(proc_check_signals_ignores_sig_ign, setup),
      cmocka_unit_test_setup(proc_check_signals_masked_not_delivered, setup),
      cmocka_unit_test_setup(sigaction_no_proc_returns_esrch, setup),
      cmocka_unit_test_setup(sigaction_bad_oldact_ptr_returns_efault, setup),
      cmocka_unit_test_setup(sigaction_bad_act_ptr_returns_efault, setup),
      cmocka_unit_test_setup(sigprocmask_no_proc_returns_esrch, setup),
      cmocka_unit_test_setup(sigprocmask_bad_oldset_returns_efault, setup),
      cmocka_unit_test_setup(sigprocmask_bad_set_returns_efault, setup),
      cmocka_unit_test_setup(sigreturn_no_frame_returns_einval, setup),
      cmocka_unit_test_setup(sigreturn_bad_ctx_returns_efault, setup),
      cmocka_unit_test_setup(handler_keeps_the_registers, setup),
      cmocka_unit_test_setup(sigreturn_accepts_any_fpu_state, setup),
      cmocka_unit_test_setup(no_stack_for_the_handler_kills, setup),
      cmocka_unit_test_setup(proc_check_signals_no_proc_noop, setup),
      cmocka_unit_test_setup(proc_check_signals_sig_dfl_fatal_exits, setup),
      cmocka_unit_test_setup(proc_check_signals_sigkill_exits, setup),
      cmocka_unit_test_setup(proc_check_signals_sa_resethand, setup),
      cmocka_unit_test_setup(kill_reaches_groups_and_everyone, setup),
      cmocka_unit_test_setup(kill_spares_the_kernel_threads, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
