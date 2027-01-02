/**
 * @file src/kernel/sys/sys_proc.c
 * @brief Process syscalls: PID queries, fork, exec, wait, clone, identity.
 *
 * All user pointers (path strings, argv/envp vectors, wait-status buffers)
 * are validated through the VMM before any kernel-side access.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/internal.h>
#include <alcor2/sys/user.h>

#define ALCOR_CLONE_THREAD_REQUIRED                                            \
  (ALCOR_CLONE_VM | ALCOR_CLONE_FS | ALCOR_CLONE_FILES | ALCOR_CLONE_SIGHAND | \
   ALCOR_CLONE_THREAD)
#define ALCOR_CLONE_THREAD_SUPPORTED                                           \
  (ALCOR_CLONE_THREAD_REQUIRED | ALCOR_CLONE_SYSVSEM | ALCOR_CLONE_SETTLS |    \
   ALCOR_CLONE_PARENT_SETTID | ALCOR_CLONE_CHILD_CLEARTID |                    \
   ALCOR_CLONE_DETACHED | ALCOR_CLONE_CHILD_SETTID)

#define MAX_EXEC_ARGS PROC_MAX_ARGV
#define MAX_ARG_LEN   PROC_MAX_ARG_STRLEN

/** @brief Copy a NULL-terminated vector of user strings, NULL is an empty one.
 */
static i64
    copy_user_strvec(char **user_vec, char text[][MAX_ARG_LEN], char *copy[])
{
  int n = 0;
  for(; user_vec; n++) {
    if(!user_range_ok((u64)&user_vec[n], sizeof(char *)))
      return -EFAULT;
    const char *string = user_vec[n];
    if(!string)
      break;
    if(n == MAX_EXEC_ARGS)
      return -E2BIG;
    if(!user_string_ok((u64)string))
      return -EFAULT;
    if(kstrlen(string) >= MAX_ARG_LEN)
      return -E2BIG;
    kstrncpy(text[n], string, MAX_ARG_LEN);
    copy[n] = text[n];
  }
  copy[n] = NULL;
  return 0;
}

/** @brief Return the calling process's PID (or 1 if no process is running). */
kern_err_t sys_getpid(u64, u64, u64, u64, u64, u64)
{
  proc_t *p = proc_current();
  return (kern_err_t)(p ? proc_leader(p)->pid : 1);
}

/** @brief Return the calling thread's TID. */
kern_err_t sys_gettid(u64, u64, u64, u64, u64, u64)
{
  proc_t *p = proc_current();
  return (kern_err_t)(p ? p->pid : 1);
}

/** @brief Return the calling process's parent PID. */
kern_err_t sys_getppid(u64, u64, u64, u64, u64, u64)
{
  proc_t *p = proc_current();
  return (kern_err_t)(p ? proc_leader(p)->parent_pid : 0);
}

kern_err_t sys_setpgid(u64 pid, u64 pgid, u64, u64, u64, u64)
{
  return (i64)pgid < 0 ? -EINVAL : proc_set_group(pid, pgid);
}

kern_err_t sys_setsid(u64, u64, u64, u64, u64, u64)
{
  return proc_new_session();
}

kern_err_t sys_getpgid(u64 pid, u64, u64, u64, u64, u64)
{
  proc_t *p = pid ? proc_get(pid) : proc_current();
  return p ? (kern_err_t)proc_leader(p)->pgid : -ESRCH;
}

kern_err_t sys_getsid(u64 pid, u64, u64, u64, u64, u64)
{
  proc_t *p = pid ? proc_get(pid) : proc_current();
  return p ? (kern_err_t)proc_leader(p)->sid : -ESRCH;
}

kern_err_t sys_getpgrp(u64, u64, u64, u64, u64, u64)
{
  return sys_getpgid(0, 0, 0, 0, 0, 0);
}

/**
 * @brief Duplicate the calling process (@c clone).
 *
 * Supports the musl thread flag set and the existing vfork/fork-style uses.
 */
kern_err_t
    sys_clone(u64 flags, u64 child_stack, u64 ptid, u64 ctid, u64 tls, u64)
{
  if(flags > 0xFFFFFFFFu)
    return -EINVAL;
  u32 clone_flags = (u32)flags;

  if(clone_flags & ALCOR_CLONE_THREAD) {
    if((clone_flags & ~ALCOR_CLONE_THREAD_SUPPORTED) ||
       (clone_flags & ALCOR_CLONE_THREAD_REQUIRED) !=
           ALCOR_CLONE_THREAD_REQUIRED ||
       !child_stack)
      return -EINVAL;

    if((clone_flags & ALCOR_CLONE_PARENT_SETTID) &&
       !user_range_writable(ptid, sizeof(u32)))
      return -EFAULT;
    if((clone_flags &
        (ALCOR_CLONE_CHILD_SETTID | ALCOR_CLONE_CHILD_CLEARTID)) &&
       !user_range_writable(ctid, sizeof(u32)))
      return -EFAULT;
  } else if(clone_flags &
            ~(ALCOR_CLONE_VM | ALCOR_CLONE_VFORK | ALCOR_CSIGNAL)) {
    return -EINVAL;
  }

  const syscall_frame_t *frame = syscall_get_current_frame();
  if(!frame)
    return -EINVAL;

  if(child_stack != 0 && !vmm_is_user_ptr((void *)child_stack))
    return -EFAULT;

  return proc_clone(frame, child_stack, clone_flags, ptid, ctid, tls);
}

/** @brief Duplicate the calling process (@c fork). */
kern_err_t sys_fork(u64, u64, u64, u64, u64, u64)
{
  const syscall_frame_t *frame = syscall_get_current_frame();
  if(!frame)
    return -EINVAL;
  return proc_fork(frame);
}

typedef struct
{
  char  path[VFS_PATH_MAX];
  char *argv[MAX_EXEC_ARGS + 1];
  char *envp[MAX_EXEC_ARGS + 1];
  char  argv_text[MAX_EXEC_ARGS][MAX_ARG_LEN];
  char  envp_text[MAX_EXEC_ARGS][MAX_ARG_LEN];
} exec_args_t;

static i64
    copy_exec_args(exec_args_t *args, const char *path, u64 argv, u64 envp)
{
  if(kstrlen(path) >= sizeof(args->path))
    return -ENAMETOOLONG;
  kstrncpy(args->path, path, sizeof(args->path));
  i64 ret = copy_user_strvec((char **)argv, args->argv_text, args->argv);
  if(ret == 0)
    ret = copy_user_strvec((char **)envp, args->envp_text, args->envp);
  if(ret == 0 && !args->argv[0]) {
    args->argv[0] = args->path;
    args->argv[1] = NULL;
  }
  return ret;
}

/** @brief Run the program at @p pathname in place of the current one. */
kern_err_t sys_execve(u64 pathname, u64 argv, u64 envp, u64, u64, u64)
{
  if(!user_string_ok(pathname))
    return -EFAULT;
  exec_args_t *args = kmalloc(sizeof(*args));
  if(!args)
    return -ENOMEM;

  i64 ret = copy_exec_args(args, (const char *)pathname, argv, envp);
  i64 fd  = ret < 0 ? ret : vfs_open(args->path, O_RDONLY);
  if(fd >= 0) {
    ret = proc_exec(args->path, fd, args->argv, args->envp);
    vfs_close(fd);
  } else {
    ret = fd;
  }
  kfree(args);
  if(ret < 0)
    return ret;

  const proc_t    *p     = proc_current();
  syscall_frame_t *frame = syscall_get_current_frame();
  *frame                 = (syscall_frame_t) {
                      .rip    = p->user_rip,
                      .rsp    = p->user_rsp,
                      .rflags = p->user_rflags,
  };
  return 0;
}

/** @brief Terminate the calling process with @p status. */
kern_err_t sys_exit(u64 status, u64, u64, u64, u64, u64)
{
  proc_exit((i64)(status & 0xFF));
}

/** @brief Terminate all threads in the current process group. */
kern_err_t sys_exit_group(u64 status, u64, u64, u64, u64, u64)
{
  proc_exit_group((i64)(status & 0xFF));
}

/**
 * @brief Wait for a child process to change state (@c wait4).
 *
 * Delegates to ::proc_waitpid.  @p wstatus is written only when non-NULL and
 * the call returns a valid child PID.  @p rusage is ignored.
 */
kern_err_t sys_wait4(u64 pid, u64 wstatus, u64 options, u64, u64, u64)
{
  i32  kstatus     = 0;
  i32 *kstatus_ptr = wstatus ? &kstatus : NULL;

  i64  ret = proc_waitpid((i64)pid, kstatus_ptr, (i32)options);
  if(ret > 0 && wstatus) {
    if(copy_to_user(wstatus, &kstatus, sizeof(kstatus)) < 0)
      return -EFAULT;
  }

  return ret;
}

/** @brief Return the calling process's real user ID (always 0 - root). */
kern_err_t sys_getuid(u64, u64, u64, u64, u64, u64)
{
  return 0;
}

/** @brief Return the calling process's real group ID (always 0 - root). */
kern_err_t sys_getgid(u64, u64, u64, u64, u64, u64)
{
  return 0;
}

/** @brief Return the calling process's effective user ID (always 0 - root). */
kern_err_t sys_geteuid(u64, u64, u64, u64, u64, u64)
{
  return 0;
}

/** @brief Return the calling process's effective group ID (always 0 - root). */
kern_err_t sys_getegid(u64, u64, u64, u64, u64, u64)
{
  return 0;
}

/** @brief Store the clear-child-tid address and return the current TID.
 */
kern_err_t sys_set_tid_address(u64 tidptr, u64, u64, u64, u64, u64)
{
  proc_t *p = proc_current();
  if(p)
    p->clear_child_tid = tidptr;
  return (kern_err_t)(p ? p->pid : 1);
}

#define ARCH_SET_GS 0x1001
#define ARCH_SET_FS 0x1002
#define ARCH_GET_FS 0x1003
#define ARCH_GET_GS 0x1004

kern_err_t sys_arch_prctl(u64 code, u64 addr, u64, u64, u64, u64)
{
  proc_t *p = proc_current();
  u64     base;

  switch(code) {
  case ARCH_SET_FS:
    if(addr >= USER_SPACE_END)
      return -EPERM;
    cpu_set_fs_base(addr);
    if(p)
      p->fs_base = addr;
    return 0;
  case ARCH_SET_GS:
    if(addr >= USER_SPACE_END)
      return -EPERM;
    cpu_set_gs_base(addr);
    return 0;
  case ARCH_GET_FS:
    base = cpu_get_fs_base();
    return copy_to_user(addr, &base, sizeof(base));
  case ARCH_GET_GS:
    base = cpu_get_gs_base();
    return copy_to_user(addr, &base, sizeof(base));
  default:
    return -EINVAL;
  }
}
