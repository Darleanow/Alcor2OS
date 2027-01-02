/**
 * @file src/kernel/sys/sys_io.c
 * @brief I/O syscalls: read, readv, write, writev, lseek, ioctl, nanosleep,
 *        select, poll.
 *
 * Every fd is dispatched through the VFS layer. Stdio (fd 0/1/2) gets its
 * behaviour from the @c /dev/tty chardev installed by @c proc_start_first;
 * the underlying tty_ops in @c dev_nodes.c handles the kbd/fb_console wiring.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/internal.h>
#include <alcor2/sys/user.h>

/**
 * @brief Read up to @p count bytes from @p fd into @p buf.
 *
 * @param fd     File descriptor to read from.
 * @param buf    User-space destination buffer (must be writable for @p count
 *               bytes).
 * @param count  Maximum bytes to read.
 * @return Bytes read on success (0 on EOF), negative @c -errno on failure
 *         (@c -EFAULT, @c -EBADF, etc.).
 */
kern_err_t sys_read(u64 fd, u64 buf, u64 count, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(!user_range_ok(buf, count))
    return -EFAULT;
  if(count == 0)
    return 0;

  return vfs_read((i64)fd, (void *)buf, count);
}

/**
 * @brief Write @p count bytes from @p buf to @p fd.
 *
 * @param fd     File descriptor to write to.
 * @param buf    User-space source buffer (must be readable for @p count
 *               bytes).
 * @param count  Bytes to write.
 * @return Bytes written on success, negative @c -errno on failure.
 */
kern_err_t sys_write(u64 fd, u64 buf, u64 count, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(!user_range_ok(buf, count))
    return -EFAULT;
  if(count == 0)
    return 0;

  return vfs_write((i64)fd, (void *)buf, count);
}

/** @brief Reposition the file offset of @p fd (@c lseek). */
kern_err_t sys_lseek(u64 fd, u64 offset, u64 whence, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  return vfs_seek((i64)fd, (i64)offset, (i32)whence);
}

/**
 * @brief Perform a device control operation on @p fd.
 *
 * Every request is routed through the VFS: tty_ops in @c dev_nodes.c handles
 * the stdio termios + ALCOR2/FB_CONSOLE ioctls, mouse_ops handles
 * @c /dev/mouse, and pipes / regular files return @c -ENOTTY.
 */
kern_err_t sys_ioctl(u64 fd, u64 request, u64 arg, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;
  return vfs_ioctl((i64)fd, request, arg);
}

/** @brief Sleep for @p req, a @c struct @c timespec. @p rem gets what is left
 * when a signal ends the sleep. */
kern_err_t sys_nanosleep(u64 req, u64 rem, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;

  i64 ts[2]; /* seconds, nanoseconds */
  if(copy_from_user(ts, req, sizeof(ts)) < 0)
    return -EFAULT;
  if(ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000)
    return -EINVAL;

  u64 deadline = pit_get_ns() + (u64)ts[0] * 1000000000ull + (u64)ts[1];
  i64 ret      = 0;
  while(ret == 0 && pit_get_ns() < deadline)
    ret = proc_wait(ts, deadline); /* nobody wakes this channel */
  if(ret != -ERESTART)
    return 0;

  u64 now  = pit_get_ns();
  u64 left = now < deadline ? deadline - now : 0;
  ts[0]    = (i64)(left / 1000000000ull);
  ts[1]    = (i64)(left % 1000000000ull);
  if(rem && copy_to_user(rem, ts, sizeof(ts)) < 0)
    return -EFAULT;
  return -EINTR;
}

/** @brief Scatter-gather read: read from @p fd into @p iovcnt buffers. */
struct iovec
{
  void *iov_base;
  u64   iov_len;
};

#define IOV_MAX 1024

kern_err_t sys_readv(u64 fd, u64 iov_ptr, u64 iovcnt, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(iovcnt == 0 || iovcnt > IOV_MAX)
    return -EINVAL;
  if(!user_range_ok(iov_ptr, iovcnt * sizeof(struct iovec)))
    return -EFAULT;

  const struct iovec *vec   = (const struct iovec *)iov_ptr;
  u64                 total = 0;

  for(u64 i = 0; i < iovcnt; i++) {
    if(!vec[i].iov_base || vec[i].iov_len == 0)
      continue;
    if(!user_range_ok((u64)vec[i].iov_base, vec[i].iov_len))
      return -EFAULT;

    u64 chunk = sys_read(fd, (u64)vec[i].iov_base, vec[i].iov_len, 0, 0, 0);
    if((i64)chunk < 0)
      return (kern_err_t)chunk;
    total += chunk;
    if(chunk < vec[i].iov_len)
      break;
  }

  return (kern_err_t)total;
}

/**
 * @brief Gathered-write across @p iovcnt iovecs into @p fd.
 *
 * Each iovec is a separate ::sys_write.
 *
 * @param fd      File descriptor to write to.
 * @param iov     User-space pointer to @c struct @c iovec array.
 * @param iovcnt  Number of iovecs in the array.
 * @return Total bytes written on success, negative @c -errno on failure.
 */
kern_err_t sys_writev(u64 fd, u64 iov, u64 iovcnt, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(iovcnt > IOV_MAX)
    return -EINVAL;
  if(iovcnt && !user_range_ok(iov, iovcnt * sizeof(struct iovec)))
    return -EFAULT;

  const struct iovec *vec   = (const struct iovec *)iov;
  u64                 total = 0;
  for(u64 i = 0; i < iovcnt; i++) {
    if(vec[i].iov_base && vec[i].iov_len > 0) {
      u64 written =
          sys_write(fd, (u64)vec[i].iov_base, vec[i].iov_len, 0, 0, 0);
      if((i64)written < 0)
        return (kern_err_t)written;
      total += written;
    }
  }
  return (kern_err_t)total;
}

#define SEL_NFDBITS    64
#define SEL_FDSET_LONG 16
#define SEL_FDSET_SZ   (SEL_FDSET_LONG * sizeof(unsigned long))

/** @brief Test whether bit @p fd is set in the @c fd_set @p s. */
static inline bool sel_fdisset(const unsigned long *s, u32 fd)
{
  if(fd >= SEL_FDSET_LONG * SEL_NFDBITS)
    return false;
  return (s[fd / SEL_NFDBITS] & (1UL << (fd % SEL_NFDBITS))) != 0;
}

/** @brief Clear bit @p fd in the @c fd_set @p s. */
static inline void sel_fdclr(unsigned long *s, u32 fd)
{
  if(fd < SEL_FDSET_LONG * SEL_NFDBITS)
    s[fd / SEL_NFDBITS] &= ~(1UL << (fd % SEL_NFDBITS));
}

/** @brief Return positive if @p fd has data available, 0 if not, negative on
 * error. */
static i32 sel_read_ready(u64 fd)
{
  if(fd >= VFS_MAX_FD)
    return -EBADF;
  return vfs_select_read_ready((i64)fd);
}

/** @brief Return positive if @p fd can accept a write, 0 if not, negative on
 * error. */
static i32 sel_write_ready(u64 fd)
{
  if(fd >= VFS_MAX_FD)
    return -EBADF;
  return vfs_select_write_ready((i64)fd);
}

/** POSIX @c poll(2) event bits (subset). */
#define POLL__IN       0x001
#define POLL__PRI      0x002
#define POLL__OUT      0x004
#define POLL__NVAL     0x020
#define POLL__MAX_NFDS VFS_MAX_FD

typedef struct
{
  i32 fd;
  i16 events;
  i16 revents;
} poll__fd_abi_t;

/** @brief Return @c true if @p fd is open (including unmapped stdio fds). */
static bool poll__fd_is_open(i32 fd)
{
  if(fd < 0)
    return false;
  return vfs_fd_is_valid(fd);
}

/** @brief Fill @p e->revents for one poll entry; return non-zero if ready. */
static int poll__fill_one(poll__fd_abi_t *e)
{
  e->revents = 0;
  if(e->fd < 0)
    return 0;
  if(!poll__fd_is_open(e->fd)) {
    e->revents = POLL__NVAL;
    return 1;
  }

  i16 want = e->events;
  if(want & (POLL__IN | POLL__PRI)) {
    i32 st = sel_read_ready((u64)e->fd);
    if(st > 0) {
      if(want & POLL__IN)
        e->revents |= POLL__IN;
      if(want & POLL__PRI)
        e->revents |= POLL__PRI;
    }
  }
  if(want & POLL__OUT) {
    i32 st = sel_write_ready((u64)e->fd);
    if(st > 0)
      e->revents |= POLL__OUT;
  }
  return e->revents != 0;
}

/**
 * @brief Scan @p nfds descriptors and fill @p rout / @p wout / @p eout.
 *
 * Copies @p rin / @p win into the output sets, then clears each bit that is
 * not ready.  @p eout is always zeroed (no exceptional condition support).
 * Returns negative errno on the first bad fd, otherwise 0 with @p *total set.
 */
static i32 select_scan(
    u32 nfds, const unsigned long *rin, const unsigned long *win,
    unsigned long *rout, unsigned long *wout, unsigned long *eout, int *total
)
{
  int n = 0;
  kmemcpy(rout, rin, SEL_FDSET_SZ);
  kmemcpy(wout, win, SEL_FDSET_SZ);
  kzero(eout, SEL_FDSET_SZ);

  for(u32 fd = 0; fd < nfds; fd++) {
    if(sel_fdisset(rin, fd)) {
      i32 st = sel_read_ready(fd);
      if(st < 0)
        return st;
      if(!st)
        sel_fdclr(rout, fd);
      else
        n++;
    }
    if(sel_fdisset(win, fd)) {
      i32 st = sel_write_ready(fd);
      if(st < 0)
        return st;
      if(!st)
        sel_fdclr(wout, fd);
      else
        n++;
    }
  }

  *total = n;
  return 0;
}

/** @brief When a wait ends: never, or at a time compared to ::pit_get_ns. */
typedef struct
{
  bool never;
  u64  at;
} time_limit_t;

/** @brief Wait for a file event. Returns 1 to check again, 0 once the time is
 * over, or @c -EINTR. */
static i32 wait_for_files(u32 seen, const time_limit_t *limit)
{
  if(!limit->never && pit_get_ns() >= limit->at)
    return 0;
  return proc_wait_io(seen, limit->never ? 0 : limit->at) == -ERESTART ? -EINTR
                                                                       : 1;
}

/** @brief Read the @c struct @c timeval of select, a null pointer is never. */
static i32 select_time_limit(u64 timeout, time_limit_t *limit)
{
  i64 tv[2]; /* seconds, microseconds */
  limit->never = timeout == 0;
  if(limit->never)
    return 0;
  if(copy_from_user(tv, timeout, sizeof(tv)) < 0)
    return -EFAULT;
  if(tv[0] < 0 || tv[1] < 0 || tv[1] >= 1000000)
    return -EINVAL;
  limit->at = pit_get_ns() + (u64)tv[0] * 1000000000ull + (u64)tv[1] * 1000;
  return 0;
}

/**
 * @brief Wait until a file of the sets is ready (@c select).
 *
 * The sets are replaced with the files that are ready, none after @p timeout.
 */
kern_err_t sys_select(
    u64 nfds_u, u64 readfds, u64 writefds, u64 exceptfds, u64 timeout, u64 a6
)
{
  (void)a6;

  if(nfds_u > SEL_FDSET_SZ * 8)
    return -EINVAL;
  u32           nfds                = (u32)nfds_u;
  u64           size                = ((u64)nfds + 7) / 8;
  unsigned long rin[SEL_FDSET_LONG] = {0}, win[SEL_FDSET_LONG] = {0};
  unsigned long rout[SEL_FDSET_LONG], wout[SEL_FDSET_LONG],
      eout[SEL_FDSET_LONG];

  size = (size + sizeof(long) - 1) & ~(sizeof(long) - 1);
  if((readfds && copy_from_user(rin, readfds, size) < 0) ||
     (writefds && copy_from_user(win, writefds, size) < 0) ||
     (exceptfds && !user_range_ok(exceptfds, size)))
    return -EFAULT;

  time_limit_t limit;
  i32          ret = select_time_limit(timeout, &limit);
  if(ret < 0)
    return ret;

  int ready;
  do {
    u32 seen = proc_io_events();
    ret      = select_scan(nfds, rin, win, rout, wout, eout, &ready);
    if(ret == 0 && ready == 0)
      ret = wait_for_files(seen, &limit);
    else if(ret == 0)
      break;
  } while(ret > 0);
  if(ret < 0)
    return ret;

  if((readfds && copy_to_user(readfds, rout, size) < 0) ||
     (writefds && copy_to_user(writefds, wout, size) < 0) ||
     (exceptfds && copy_to_user(exceptfds, eout, size) < 0))
    return -EFAULT;
  return ready;
}

/** @brief Wait until one of @p nfds_u files is ready (@c poll). */
kern_err_t sys_poll(u64 fds, u64 nfds_u, u64 timeout_u, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(nfds_u > POLL__MAX_NFDS)
    return -EINVAL;
  poll__fd_abi_t local[POLL__MAX_NFDS];
  u32            nfds = (u32)nfds_u;
  u64            size = nfds * sizeof(*local);
  if(nfds && copy_from_user(local, fds, size) < 0)
    return -EFAULT;

  i32          timeout_ms = (i32)timeout_u;
  time_limit_t limit      = {
           .never = timeout_ms < 0,
           .at    = pit_get_ns() + (u64)timeout_ms * 1000000ull,
  };
  i32 ready;
  i32 ret;
  do {
    u32 seen = proc_io_events();
    ready    = 0;
    for(u32 i = 0; i < nfds; i++)
      ready += poll__fill_one(&local[i]);
    ret = ready ? 0 : wait_for_files(seen, &limit);
  } while(ret > 0);
  if(ret < 0)
    return ret;
  if(nfds && copy_to_user(fds, local, size) < 0)
    return -EFAULT;
  return ready;
}
