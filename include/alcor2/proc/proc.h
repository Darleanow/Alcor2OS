/**
 * @file include/alcor2/proc/proc.h
 * @brief Process management and scheduling.
 *
 * Each process has its own address space, kernel stack, and user context.
 * Supports fork, exec, wait, and exit primitives.
 */

#ifndef ALCOR2_PROC_H
#define ALCOR2_PROC_H

#include <alcor2/arch/fpu.h>
#include <alcor2/fs/limits.h>
#include <alcor2/ktermios.h>
#include <alcor2/proc/sched.h>
#include <alcor2/proc/signal.h>
#include <alcor2/types.h>

/* Forward declaration - callers that dereference syscall_frame_t fields must
 * include <alcor2/arch/cpu.h> directly. */
typedef struct syscall_frame syscall_frame_t;
typedef struct elf_image     elf_image_t;

/** @brief Maximum number of processes. */
#define PROC_MAX 64

/** @brief Max argv entries for execve / ELF stack build (clang -> cc1 needs
 * many). */
#define PROC_MAX_ARGV 128

/** @brief Max length of one argv string / exec path snapshot (bytes). */
#define PROC_MAX_ARG_STRLEN 384

/** @brief Maximum process name length. */
#define PROC_NAME_MAX 32

/** @brief Canonical kbd line edit + ready buffers (stdin discipline). */
#define PROC_KBD_LINE_CAP 256

/** @brief Stored path for @c /proc/self/exe (LLVM, musl @c realpath). */
#define PROC_EXE_PATH_MAX 256

/** @brief First process. It gets the processes that lose their parent. */
#define INIT_PID 1

/** @brief Kernel stack size per process. */
#define PROC_KERNEL_STACK (8ULL * 1024)

/** Linux clone flags used by musl. */
#define ALCOR_CLONE_VM             0x00000100u
#define ALCOR_CLONE_FS             0x00000200u
#define ALCOR_CLONE_FILES          0x00000400u
#define ALCOR_CLONE_SIGHAND        0x00000800u
#define ALCOR_CLONE_VFORK          0x00004000u
#define ALCOR_CLONE_THREAD         0x00010000u
#define ALCOR_CLONE_SYSVSEM        0x00040000u
#define ALCOR_CLONE_SETTLS         0x00080000u
#define ALCOR_CLONE_PARENT_SETTID  0x00100000u
#define ALCOR_CLONE_CHILD_CLEARTID 0x00200000u
#define ALCOR_CLONE_DETACHED       0x00400000u
#define ALCOR_CLONE_CHILD_SETTID   0x01000000u
#define ALCOR_CSIGNAL              0x000000ffu

/** @brief waitpid option: return immediately if no child has exited. */
#define WNOHANG 1

/**
 * @brief Process states.
 */
typedef enum
{
  PROC_STATE_FREE = 0,
  PROC_STATE_READY,
  PROC_STATE_RUNNING,
  PROC_STATE_BLOCKED,
  PROC_STATE_EXITED_THREAD,
  PROC_STATE_ZOMBIE
} proc_state_t;

/**
 * @brief Process Control Block.
 */
typedef struct proc
{
  u64  pid;
  u64  parent_pid;
  u64  pgid; /**< Process group, 0 for a kernel thread. */
  u64  sid;  /**< Session. */
  char name[PROC_NAME_MAX];
  /** @brief Last successfully executed file (for readlink("/proc/self/exe")).
   */
  char exe_path[PROC_EXE_PATH_MAX];
  /** @brief Current working directory; updated by chdir, inherited on fork. */
  char         cwd[VFS_PATH_MAX];
  proc_state_t state;
  i64          exit_code;
  u64          cr3;
  /** NULL for the leader, which owns the address space, files and signals. */
  struct proc *leader;
  void        *kernel_stack;
  void        *kernel_stack_top;
  u64          saved_rsp;
  u64          user_rip;
  u64          user_rsp;
  u64          user_rflags;
  u64          fs_base;
  u64          clear_child_tid;
  u32          thread_count;
  /** If non-zero, parent is blocked in vfork-style clone until this child execs
   * or exits. */
  u64 vfork_waiting_for;
  /** Empty private page table reserved while borrowing the parent's CR3. */
  u64 vfork_private_cr3;
  /** What a BLOCKED process waits for, see @ref proc_sleep. */
  const void *wait_channel;
  u64         wake_at; /**< Time limit of the wait, 0 if there is none. */
  /** The wait cannot be given up: a driver is in the middle of a command. */
  bool wait_locked;
  u64  program_break;
  u64  mmap_base;
  /** Backing metadata for demand-paged executable segments. */
  elf_image_t *elf_image;

  /** @name Signal state */
  u64           sig_pending;       /**< Bitmask of pending signals */
  u64           sig_mask;          /**< Bitmask of blocked signals */
  k_sigaction_t sig_actions[NSIG]; /**< Per-signal action table */

  /** Emulated TTY attributes (TCGETS/TCSETS on fd 0/1/2 and pipe ends). */
  k_termios_t termios;
  /** @name Keyboard line discipline (ICANON) */
  u32  kbd_edit_len;
  u32  kbd_ready_len;
  char kbd_edit[PROC_KBD_LINE_CAP];
  char kbd_ready[PROC_KBD_LINE_CAP];
  bool kbd_eof; /**< Ctrl-D was typed, the next read returns 0. */

  /** @brief Pointer to the saved registers of the currently executing syscall.
   * Required for rt_sigreturn and clone/fork to access user registers. */
  syscall_frame_t *current_frame;
  u64              syscall_number; /**< To run it again after a signal. */

  /** @brief Per-process fd table; each entry is an index into the global
   * open file table, or -1 for closed. Inherited on fork, preserved across
   * exec, released on exit. */
  i32 fds[VFS_MAX_FD];
  /** @brief Per-fd close-on-exec flags. 1 = fd is closed on execve, 0 = not.
   * This is a per-descriptor attribute (not per open-file-description), so
   * dup/dup2 always clears it on the new fd. */
  u8          fd_cloexec[VFS_MAX_FD];

  fpu_state_t fpu;
} proc_t;

static inline proc_t *proc_leader(proc_t *p)
{
  return p && p->leader ? p->leader : p;
}

/**
 * @brief Initialize process subsystem.
 */
void proc_init(void);

/**
 * @brief Get the current running process.
 * @return Pointer to current process or NULL.
 */
proc_t *proc_current(void);

/**
 * @brief Timer IRQ hook: request reschedule at next syscall return.
 */
void proc_tick(void);

/**
 * @brief Syscall exit hook: run scheduler if @ref proc_tick flagged preemption.
 */
void proc_check_resched(void);

/** @brief Exit the current process with the given exit code. */
void proc_exit(i64 code) __attribute__((noreturn));
void proc_exit_group(i64 code) __attribute__((noreturn));

/** @name Page fault error code
 * @{ */
#define PF_ERROR_PRESENT  (1u << 0)
#define PF_ERROR_WRITE    (1u << 1)
#define PF_ERROR_RESERVED (1u << 3)
/** @} */

/** @brief Give the page that a user address lacks: executable, stack, lazy
 * mapping, or copy of a page shared by fork().
 * @return false if the access is an error. */
bool proc_handle_page_fault(u64 address, u64 error_code);

/**
 * @brief Wait for any child or specific child process.
 * @param pid -1 = any child, >0 = specific child, 0 = any child of the group of
 * the caller, < -1 = any child of the group -pid.
 * @param status Pointer to store exit status (can be NULL).
 * @param options WNOHANG etc (0 = block).
 * @return Child PID on success, 0 if WNOHANG and no child ready, negative on
 * error.
 */
i64 proc_waitpid(i64 pid, i32 *status, i32 options);

/**
 * @brief Fork the current process.
 * @return Child PID in parent, 0 in child, negative on error.
 */
i64 proc_fork(const void *syscall_frame);

/**
 * @brief Clone the task like fork, but the
 * child resumes with user RSP @p child_stack when non-zero (musl `posix_spawn`,
 * `faccessat` helper); when zero, same as fork (parent RSP).
 */
i64 proc_clone(
    const syscall_frame_t *frame, u64 child_stack, u32 clone_flags, u64 ptid,
    u64 ctid, u64 tls
);

/**
 * @brief Replace the program of the current process.
 *
 * The new one starts at @c user_rip with the stack @c user_rsp: the caller puts
 * them in the frame of its syscall. @p fd stays open.
 *
 * @return 0, or a negative errno: the old program is then still there.
 */
i64 proc_exec(const char *path, i64 fd, char *const argv[], char *const envp[]);

/** @brief Switch to a process (called by scheduler or exec). */
void proc_switch(proc_t *next);

/**
 * @brief Schedule the next process to run.
 */
void proc_schedule(void);

/**
 * @brief Send the signal of an interrupt key (Ctrl-C, Ctrl-\\).
 *
 * There are no process groups: every process whose terminal settings ask for
 * signals receives it.
 *
 * @return @c false if @p byte is ordinary input. Safe from IRQ.
 */
bool proc_interrupt(u8 byte);

/** @brief Before an interrupt returns to user code: run another process if one
 * was woken or if the time is over, and obey a signal that kills. */
void proc_irq_return(void);

/**
 * @brief Get process by PID.
 * @return Pointer to process or NULL.
 */
proc_t *proc_get(u64 pid);

/** @brief Session of a process group, 0 if the group does not exist. */
u64 proc_group_session(u64 pgid);

/** @brief setpgid(2): move a process or a child to the group @p pgid. */
i64 proc_set_group(u64 pid, u64 pgid);

/** @brief setsid(2). @return The new session, or a negative errno. */
i64 proc_new_session(void);

/** @brief Start the process 1. @return Only on error, a negative errno. */
i64 proc_start_first(const char *path);

#endif
