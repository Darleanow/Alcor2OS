/**
 * @file src/kernel/sys/sys_misc.c
 * @brief Misc syscalls: `uname`, time, minimal `futex`, `sched_yield`.
 */

#include <alcor2/arch/pit.h>
#include <alcor2/arch/rtc.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/internal.h>
#include <alcor2/sys/user.h>

kern_err_t sys_uname(u64 buf, u64, u64, u64, u64, u64)
{
  struct utsname
  {
    char sysname[65];
    char nodename[65];
    char release[65];
    char version[65];
    char machine[65];
  } *u = (void *)buf;
  if(!user_range_writable(buf, sizeof(*u)))
    return -EFAULT;

  kzero(u, sizeof(*u));
  kstrncpy(u->sysname, "Alcor2", 65);
  kstrncpy(u->nodename, "alcor2", 65);
  kstrncpy(u->release, ALCOR2_VERSION, 65);
  kstrncpy(u->version, "Alcor2 OS", 65);
  kstrncpy(u->machine, "x86_64", 65);
  return 0;
}

kern_err_t sys_gettimeofday(u64 tv, u64, u64, u64, u64, u64)
{
  if(!user_range_writable(tv, 16))
    return -EFAULT;

  struct
  {
    i64 tv_sec;
    i64 tv_usec;
  }  *t = (void *)tv;

  u64 ns     = rtc_boot_ns() + pit_get_ns();
  t->tv_sec  = (i64)(ns / 1000000000ULL);
  t->tv_usec = (i64)((ns % 1000000000ULL) / 1000ULL);
  return 0;
}

/* A futex is known by its address and its address space. The page behind it is
 * not: a write after fork() changes it. */

#define FUTEX_WAIT            0
#define FUTEX_WAKE            1
#define FUTEX_REQUEUE         3
#define FUTEX_CMP_REQUEUE     4
#define FUTEX_WAKE_OP         5
#define FUTEX_WAIT_BITSET     9
#define FUTEX_WAKE_BITSET     10
#define FUTEX_WAIT_REQUEUE_PI 11
#define FUTEX_CMP_REQUEUE_PI  12
#define FUTEX_PRIVATE_FLAG    128
#define FUTEX_CLOCK_REALTIME  256
#define FUTEX_COMMAND(op)     ((op) & ~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME))

#define FUTEX_QUEUE_LEN       256

static struct
{
  u64     address;
  proc_t *waiter; /**< NULL if the slot is free. */
} g_futex_q[FUTEX_QUEUE_LEN];

static bool futex_address_ok(u64 uaddr)
{
  return uaddr % sizeof(u32) == 0 && user_range_ok(uaddr, sizeof(u32));
}

static i64 copy_user_timespec(u64 ptr, u64 *ns)
{
  i64 ts[2];
  if(copy_from_user(ts, ptr, sizeof(ts)) < 0 || ts[0] < 0 || ts[1] < 0)
    return -EFAULT;
  *ns = (u64)ts[0] * 1000000000ull + (u64)ts[1];
  return 0;
}

/** @brief Wake up to @p max threads of this address space. @return How many. */
static u64 futex_wake(u64 address, u64 max)
{
  u64 space = vmm_get_current_pml4();
  u64 woken = 0;
  for(int i = 0; i < FUTEX_QUEUE_LEN && woken < max; i++) {
    const proc_t *waiter = g_futex_q[i].waiter;
    if(!waiter || waiter->cr3 != space || g_futex_q[i].address != address)
      continue;
    g_futex_q[i].waiter = NULL;
    proc_wakeup(waiter);
    woken++;
  }
  return woken;
}

void sys_futex_wake_address(u64 uaddr, u32 count)
{
  futex_wake(uaddr, count);
}

void sys_futex_cancel_waiter(u64 tid)
{
  for(int i = 0; i < FUTEX_QUEUE_LEN; i++)
    if(g_futex_q[i].waiter && g_futex_q[i].waiter->pid == tid)
      g_futex_q[i].waiter = NULL;
}

/** @brief Date of pit_get_ns() when a wait ends, 0 if it is already over. */
static u64 futex_deadline(u32 op, u64 timeout)
{
  if(FUTEX_COMMAND(op) == FUTEX_WAIT)
    return pit_get_ns() + timeout;
  u64 origin = op & FUTEX_CLOCK_REALTIME ? rtc_boot_ns() : 0;
  return timeout > origin ? timeout - origin : 0;
}

static kern_err_t futex_wait(u64 uaddr, u32 value, u64 timeout, u32 op)
{
  if(*(const volatile u32 *)uaddr != value)
    return -EAGAIN;
  proc_t *cur = proc_current();
  if(!cur)
    return -ESRCH;

  int slot = 0;
  while(slot < FUTEX_QUEUE_LEN && g_futex_q[slot].waiter)
    slot++;
  if(slot == FUTEX_QUEUE_LEN)
    return -ENOMEM;

  u64 deadline = 0;
  if(timeout) {
    if(copy_user_timespec(timeout, &deadline) < 0)
      return -EFAULT;
    deadline = futex_deadline(op, deadline);
    if(deadline == 0)
      return -ETIMEDOUT;
  }

  g_futex_q[slot].address = uaddr;
  g_futex_q[slot].waiter  = cur;
  i64 ret                 = 0;
  while(g_futex_q[slot].waiter == cur && ret == 0)
    ret = proc_wait(cur, deadline);

  if(g_futex_q[slot].waiter != cur)
    return 0;
  g_futex_q[slot].waiter = NULL;
  return ret;
}

kern_err_t sys_futex(u64 uaddr, u64 op, u64 val, u64 timeout, u64, u64 val3)
{
  if(!futex_address_ok(uaddr))
    return -EFAULT;

  switch(FUTEX_COMMAND((u32)op)) {
  case FUTEX_WAIT:
  case FUTEX_WAIT_BITSET:
  case FUTEX_WAIT_REQUEUE_PI:
    return futex_wait(uaddr, (u32)val, timeout, (u32)op);
  case FUTEX_WAKE:
  case FUTEX_WAKE_BITSET:
    return (kern_err_t)futex_wake(uaddr, val);
  /* These only save wake-ups. Wake everyone, they check their value again. */
  case FUTEX_CMP_REQUEUE:
  case FUTEX_CMP_REQUEUE_PI:
    if(*(const volatile u32 *)uaddr != (u32)val3)
      return -EAGAIN;
    return (kern_err_t)futex_wake(uaddr, FUTEX_QUEUE_LEN);
  case FUTEX_REQUEUE:
  case FUTEX_WAKE_OP:
    return (kern_err_t)futex_wake(uaddr, FUTEX_QUEUE_LEN);
  default: /* success for a PI lock would let two threads hold it */
    return -ENOSYS;
  }
}

#define CLOCK_REALTIME        0
#define CLOCK_REALTIME_COARSE 5
#define CLOCK_BOOTTIME        7

kern_err_t sys_clock_gettime(u64 clock, u64 tp, u64, u64, u64, u64)
{
  struct
  {
    i64 s;
    i64 ns;
  } *ts = (void *)tp;
  if(clock > CLOCK_BOOTTIME)
    return -EINVAL;
  if(!user_range_writable(tp, sizeof(*ts)))
    return -EFAULT;

  /* The other clocks count from the boot. */
  u64 ns = pit_get_ns();
  if(clock == CLOCK_REALTIME || clock == CLOCK_REALTIME_COARSE)
    ns += rtc_boot_ns();
  ts->s  = (i64)(ns / 1000000000ULL);
  ts->ns = (i64)(ns % 1000000000ULL);
  return 0;
}

kern_err_t sys_sched_yield(u64, u64, u64, u64, u64, u64)
{
  /* User scheduling is proc_t-based; yield through proc scheduler. */
  proc_schedule();
  return 0;
}

/**
 * @brief Stub for sched_getaffinity(pid, cpusetsize, mask).
 *
 * We have a single-CPU kernel so the affinity mask is always {0}. Writes
 * one byte (bit 0 set) into the user-supplied @p mask buffer and returns
 * the size of the populated mask in bytes (Linux convention).
 */
kern_err_t sys_sched_getaffinity(u64, u64 cpusetsize, u64 mask, u64, u64, u64)
{
  if(cpusetsize == 0 || !mask)
    return -EINVAL;

  if(!user_range_writable(mask, cpusetsize))
    return -EFAULT;

  u8 *m = (u8 *)mask;
  m[0]  = 0x01; /* CPU 0 only */
  for(u64 i = 1; i < cpusetsize; i++)
    m[i] = 0;
  return (kern_err_t)cpusetsize;
}

/** Linux rlimit struct: each value is rlim_t (u64 on x86_64). */
struct k_rlimit
{
  u64 rlim_cur;
  u64 rlim_max;
};

/* RLIMIT_* indices we care about. */
#define RLIMIT_CPU    0
#define RLIMIT_FSIZE  1
#define RLIMIT_DATA   2
#define RLIMIT_STACK  3
#define RLIMIT_CORE   4
#define RLIMIT_RSS    5
#define RLIMIT_NPROC  6
#define RLIMIT_NOFILE 7
#define RLIMIT_AS     9

/** Fill in a generous default rlimit so userland (clang/musl) doesn't bail. */
static void fill_default_rlimit(u64 resource, struct k_rlimit *out)
{
  out->rlim_cur = (u64)-1; /* RLIM_INFINITY */
  out->rlim_max = (u64)-1;

  switch(resource) {
  case RLIMIT_STACK:
    out->rlim_cur = 8ULL * 1024 * 1024;  /* 8 MiB */
    out->rlim_max = 64ULL * 1024 * 1024; /* 64 MiB */
    break;
  case RLIMIT_NOFILE:
    out->rlim_cur = 1024;
    out->rlim_max = 4096;
    break;
  case RLIMIT_NPROC:
    out->rlim_cur = 256;
    out->rlim_max = 256;
    break;
  default:
    break;
  }
}

kern_err_t sys_getrlimit(u64 resource, u64 rlim, u64, u64, u64, u64)
{
  if(!user_range_writable(rlim, sizeof(struct k_rlimit)))
    return -EFAULT;

  fill_default_rlimit(resource, (struct k_rlimit *)rlim);
  return 0;
}

kern_err_t sys_prlimit64(
    u64, u64 resource, u64 new_limit, u64 old_limit, u64 a5, u64 a6
)
{
  (void)new_limit; /* setting limits is a no-op */
  (void)a5;
  (void)a6;

  if(old_limit) {
    if(!user_range_writable(old_limit, sizeof(struct k_rlimit)))
      return -EFAULT;
    fill_default_rlimit(resource, (struct k_rlimit *)old_limit);
  }
  return 0;
}
