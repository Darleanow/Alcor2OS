/**
 * @file src/kernel/sys/sys_dispatch.c
 * @brief Numbered syscall lookup and dispatch.
 */

#include <alcor2/drivers/klog.h>
#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/internal.h>
#include <alcor2/sys/syscall.h>

/* "xmake f --trace=y" logs every syscall on the debug console */
#ifndef SYS_TRACE
  #define SYS_TRACE 0
#endif

/** @brief The supported syscalls, indexed by number. */
static const sys_def_t sys_table[SYS_MAX] = {
    [SYS_READ]              = {"read",              sys_read             },
    [SYS_WRITE]             = {"write",             sys_write            },
    [SYS_OPEN]              = {"open",              sys_open             },
    [SYS_CLOSE]             = {"close",             sys_close            },
    [SYS_STAT]              = {"stat",              sys_stat             },
    [SYS_FSTAT]             = {"fstat",             sys_fstat            },
    [SYS_LSTAT]             = {"lstat",             sys_lstat            },
    [SYS_POLL]              = {"poll",              sys_poll             },
    [SYS_LSEEK]             = {"lseek",             sys_lseek            },
    [SYS_MMAP]              = {"mmap",              sys_mmap             },
    [SYS_MPROTECT]          = {"mprotect",          sys_mprotect         },
    [SYS_MUNMAP]            = {"munmap",            sys_munmap           },
    [SYS_BRK]               = {"brk",               sys_brk              },
    [SYS_RT_SIGACTION]      = {"rt_sigaction",      sys_rt_sigaction     },
    [SYS_RT_SIGPROCMASK]    = {"rt_sigprocmask",    sys_rt_sigprocmask   },
    [SYS_RT_SIGRETURN]      = {"rt_sigreturn",      sys_rt_sigreturn     },
    [SYS_IOCTL]             = {"ioctl",             sys_ioctl            },
    [SYS_PREAD64]           = {"pread64",           sys_pread64          },
    [SYS_PWRITE64]          = {"pwrite64",          sys_pwrite64         },
    [SYS_READV]             = {"readv",             sys_readv            },
    [SYS_WRITEV]            = {"writev",            sys_writev           },
    [SYS_ACCESS]            = {"access",            sys_access           },
    [SYS_PIPE]              = {"pipe",              sys_pipe             },
    [SYS_SELECT]            = {"select",            sys_select           },
    [SYS_SCHED_YIELD]       = {"sched_yield",       sys_sched_yield      },
    [SYS_DUP]               = {"dup",               sys_dup              },
    [SYS_DUP2]              = {"dup2",              sys_dup2             },
    [SYS_NANOSLEEP]         = {"nanosleep",         sys_nanosleep        },
    [SYS_GETPID]            = {"getpid",            sys_getpid           },
    [SYS_CLONE]             = {"clone",             sys_clone            },
    [SYS_FORK]              = {"fork",              sys_fork             },
    [SYS_EXECVE]            = {"execve",            sys_execve           },
    [SYS_EXIT]              = {"exit",              sys_exit             },
    [SYS_WAIT4]             = {"wait4",             sys_wait4            },
    [SYS_KILL]              = {"kill",              sys_kill             },
    [SYS_UNAME]             = {"uname",             sys_uname            },
    [SYS_FCNTL]             = {"fcntl",             sys_fcntl            },
    [SYS_FSYNC]             = {"fsync",             sys_fsync            },
    [SYS_FDATASYNC]         = {"fdatasync",         sys_fsync            },
    [SYS_FTRUNCATE]         = {"ftruncate",         sys_ftruncate        },
    [SYS_GETDENTS]          = {"getdents",          sys_getdents         },
    [SYS_GETCWD]            = {"getcwd",            sys_getcwd           },
    [SYS_CHDIR]             = {"chdir",             sys_chdir            },
    [SYS_MKDIR]             = {"mkdir",             sys_mkdir            },
    [SYS_RMDIR]             = {"rmdir",             sys_rmdir            },
    [SYS_CREAT]             = {"creat",             sys_creat            },
    [SYS_UNLINK]            = {"unlink",            sys_unlink           },
    [SYS_SYMLINK]           = {"symlink",           sys_symlink          },
    [SYS_READLINK]          = {"readlink",          sys_readlink         },
    [SYS_RENAME]            = {"rename",            sys_rename           },
    [SYS_GETTIMEOFDAY]      = {"gettimeofday",      sys_gettimeofday     },
    [SYS_GETRLIMIT]         = {"getrlimit",         sys_getrlimit        },
    [SYS_ARCH_PRCTL]        = {"arch_prctl",        sys_arch_prctl       },
    [SYS_SYNC]              = {"sync",              sys_sync             },
    [SYS_GETTID]            = {"gettid",            sys_gettid           },
    [SYS_GETPPID]           = {"getppid",           sys_getppid          },
    [SYS_SETPGID]           = {"setpgid",           sys_setpgid          },
    [SYS_GETPGID]           = {"getpgid",           sys_getpgid          },
    [SYS_GETPGRP]           = {"getpgrp",           sys_getpgrp          },
    [SYS_SETSID]            = {"setsid",            sys_setsid           },
    [SYS_GETSID]            = {"getsid",            sys_getsid           },
    [SYS_FUTEX]             = {"futex",             sys_futex            },
    [SYS_SCHED_GETAFFINITY] = {"sched_getaffinity", sys_sched_getaffinity},
    [SYS_GETDENTS64]        = {"getdents64",        sys_getdents64       },
    [SYS_CLOCK_GETTIME]     = {"clock_gettime",     sys_clock_gettime    },
    [SYS_EXIT_GROUP]        = {"exit_group",        sys_exit_group       },
    [SYS_OPENAT]            = {"openat",            sys_openat           },
    [SYS_NEWFSTATAT]        = {"newfstatat",        sys_newfstatat       },
    [SYS_FACCESSAT]         = {"faccessat",         sys_faccessat        },
    [SYS_PIPE2]             = {"pipe2",             sys_pipe2            },
    [SYS_SIGALTSTACK]       = {"sigaltstack",       sys_sigaltstack      },
    [SYS_SET_TID_ADDRESS]   = {"set_tid_address",   sys_set_tid_address  },
    [SYS_PRLIMIT64]         = {"prlimit64",         sys_prlimit64        },
    [SYS_GETUID]            = {"getuid",            sys_getuid           },
    [SYS_GETGID]            = {"getgid",            sys_getgid           },
    [SYS_GETEUID]           = {"geteuid",           sys_geteuid          },
    [SYS_GETEGID]           = {"getegid",           sys_getegid          },
    [SYS_TKILL]             = {"tkill",             sys_tkill            },
    [SYS_TGKILL]            = {"tgkill",            sys_tgkill           },
    [SYS_ALCOR_FB_INFO]     = {"alcor_fb_info",     sys_alcor_fb_info    },
    [SYS_ALCOR_FB_MMAP]     = {"alcor_fb_mmap",     sys_alcor_fb_mmap    },
};

syscall_frame_t *syscall_get_current_frame(void)
{
  proc_t *p = proc_current();
  return p ? p->current_frame : NULL;
}

u64 syscall_dispatch(syscall_frame_t *frame)
{
  u64              num = frame->rax;
  const sys_def_t *d   = num < SYS_MAX ? &sys_table[num] : NULL;

  proc_t          *p         = proc_current();
  syscall_frame_t *old_frame = NULL;
  if(p) {
    old_frame         = p->current_frame;
    p->current_frame  = frame;
    p->syscall_number = num;
  }

  kern_err_t kret;

  if(!d || !d->handler) {
#if SYS_TRACE
    klogf("[sys] unknown syscall %d\n", (int)num);
#endif
    kret = -ENOSYS;
  } else {
#if SYS_TRACE
    klogf(
        "[sys] %s(%lx, %lx, %lx, %lx, %lx, %lx)", d->name, frame->rdi,
        frame->rsi, frame->rdx, frame->r10, frame->r8, frame->r9
    );
#endif
    kret = d->handler(
        frame->rdi, frame->rsi, frame->rdx, frame->r10, frame->r8, frame->r9
    );
#if SYS_TRACE
    klogf(" = %lx\n", (u64)kret);
#endif
  }

  if(p)
    p->current_frame = old_frame;

  proc_check_resched();

  return (u64)kret;
}
