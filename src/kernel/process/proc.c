/**
 * @file src/kernel/process/proc.c
 * @brief Life of a process: clone, exit, waitpid.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/console.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/drivers/mouse.h>
#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kbd.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/elf.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>

#include <alcor2/sys/internal.h>
#include <alcor2/sys/user.h>

#include "internal.h"

static u64 next_pid = 1;
proc_t    *current_proc;
proc_t     proc_table[PROC_MAX];

void       proc_init(void)
{
  for(int i = 0; i < PROC_MAX; i++) {
    proc_table[i].state = PROC_STATE_FREE;
    proc_table[i].pid   = 0;
  }
}

proc_t *proc_current(void)
{
  return current_proc;
}

proc_t *proc_get(u64 pid)
{
  for(int i = 0; i < PROC_MAX; i++) {
    if(proc_table[i].pid == pid && proc_table[i].state != PROC_STATE_FREE) {
      return &proc_table[i];
    }
  }
  return NULL;
}

/**
 * @brief Allocate a free process slot from the process table.
 *
 * The slot is zeroed, so nothing of its previous owner survives.
 */
static proc_t *proc_alloc(void)
{
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state != PROC_STATE_FREE)
      continue;

    kzero(p, sizeof *p);
    p->thread_count = 1;
    fpu_state_init(&p->fpu);

    /* Re-establish the few fields that are not zero-valued in their fresh
     * state. Everything else (signal actions / mask / pending, exit_code,
     * fs_base, fd_cloexec, ...) is correctly zero from kzero. */
    vfs_proc_init_fds(p->fds);
    kstrncpy(p->cwd, "/", 2);

    return p;
  }
  return NULL;
}

bool proc_kernel_thread(const char *name, void (*body)(void))
{
  proc_t *p = proc_alloc();
  if(!p)
    return false;
  p->cr3          = vmm_create_address_space();
  p->kernel_stack = kmalloc(PROC_KERNEL_STACK);
  if(!p->cr3 || !p->kernel_stack) {
    if(p->cr3)
      vmm_destroy_user_mappings(p->cr3);
    kfree(p->kernel_stack);
    return false;
  }
  p->kernel_stack_top = (void *)((u64)p->kernel_stack + PROC_KERNEL_STACK);
  p->pid              = next_pid++;
  kstrncpy(p->name, name, PROC_NAME_MAX);

  /* context_switch pops six registers, then returns to the body. */
  u64 *ksp = (u64 *)p->kernel_stack_top - 8;
  kzero(ksp, 8 * sizeof(u64));
  ksp[6]       = (u64)body;
  p->saved_rsp = (u64)ksp;
  p->state     = PROC_STATE_READY;
  return true;
}

/* @p code is the status, or the opposite of the signal that ends it. */
void proc_exit_group(i64 code)
{
  proc_t *leader = proc_leader(current_proc);
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *t = &proc_table[i];
    if(t == current_proc || t == leader || t->state == PROC_STATE_FREE ||
       proc_leader(t) != leader)
      continue;
    while(t->wait_locked)
      proc_schedule();
    sys_futex_cancel_waiter(t->pid);
    kfree(t->kernel_stack);
    t->state = PROC_STATE_FREE;
  }
  if(leader != current_proc)
    sys_futex_cancel_waiter(leader->pid);
  leader->thread_count = 1;
  proc_exit(code);
}

void proc_set_modes(u32 modes, bool on)
{
  static u32 active;
  proc_t    *self = proc_leader(current_proc);
  self->modes     = on ? self->modes | modes : self->modes & ~modes;

  u32 wanted = 0;
  for(int i = 0; i < PROC_MAX; i++)
    if(proc_table[i].state != PROC_STATE_FREE)
      wanted |= proc_table[i].modes;
  u32 changed = wanted ^ active;
  active      = wanted;
  if(changed & MODE_KEY_RELEASES)
    kbd_set_release_events(wanted & MODE_KEY_RELEASES);
  if(changed & MODE_MOUSE_RELATIVE)
    mouse_set_relative(wanted & MODE_MOUSE_RELATIVE);
  if(changed & MODE_FAST_TIMER)
    pit_set_frequency(
        (wanted & MODE_FAST_TIMER) ? PIT_TICK_HZ_FAST : PIT_TICK_HZ
    );
  if(changed & wanted & MODE_OWN_SCREEN)
    fb_console_yield();
  else if(changed & MODE_OWN_SCREEN)
    fb_console_reclaim();
}

/** @brief Wake a process that can be in waitpid. */
static void notify_parent(u64 pid)
{
  const proc_t *parent = proc_get(pid);
  if(!parent)
    return;
  proc_signal(pid, SIGCHLD);
  proc_wakeup(parent);
}

static bool user_word_ok(u64 address)
{
  return address % sizeof(u32) == 0 &&
         user_range_writable(address, sizeof(u32));
}

void proc_exit(i64 code)
{
  proc_t *p = current_proc;
  if(!p) {
    console_print("[PROC] No current process to exit!\n");
    for(;;)
      cpu_halt();
  }

  proc_t *leader = proc_leader(p);
  sys_futex_cancel_waiter(p->pid);
  if(user_word_ok(p->clear_child_tid)) {
    *(volatile u32 *)p->clear_child_tid = 0;
    sys_futex_wake_address(p->clear_child_tid, 1);
  }
  if(leader->thread_count)
    leader->thread_count--;
  if(p != leader) {
    for(int i = 0; i < PROC_MAX; i++)
      if(proc_table[i].parent_pid == p->pid)
        proc_table[i].parent_pid = leader->pid;
    proc_retire_stack(p->kernel_stack);
    p->state = PROC_STATE_FREE;
  } else if(leader->thread_count) {
    leader->state = PROC_STATE_EXITED_THREAD;
  }
  if(leader->thread_count) {
    proc_schedule();
    for(;;)
      cpu_halt();
  }
  p = leader;
  if(p->pid == INIT_PID) {
    console_print("[PROC] init ended, the system stops\n");
    cpu_halt();
  }
  proc_detach_vfork_mm(p);
  proc_vfork_wake_parent(p);
  p->exit_code = code;

  proc_set_modes(MODE_ALL, false);
  vfs_proc_release_fds(p->fds);
  proc_release_image(p);
  p->state = PROC_STATE_ZOMBIE;

  /* Init reaps the children, some can have ended already. */
  for(int i = 0; i < PROC_MAX; i++)
    if(proc_table[i].parent_pid == p->pid)
      proc_table[i].parent_pid = INIT_PID;
  notify_parent(INIT_PID);
  notify_parent(p->parent_pid);

  /* Schedule another process */
  proc_schedule();

  /* Should never reach here */
  for(;;)
    cpu_halt();
}

static void reap_child(proc_t *child)
{
  vmm_destroy_user_mappings(child->cr3);
  kfree(child->kernel_stack);
  child->state = PROC_STATE_FREE;
}

const char *proc_name(const proc_t *p)
{
  return p ? p->name : "(none)";
}

extern void proc_fork_child_entry(void);

static void setup_child_stack(
    proc_t *child, const syscall_frame_t *frame, u64 child_rsp
)
{
  child->user_rip    = frame->rip;
  child->user_rsp    = child_rsp;
  child->user_rflags = frame->rflags;

  /* context_switch restores six registers, then returns to the trampoline. */
  syscall_frame_t *child_frame = (syscall_frame_t *)child->kernel_stack_top - 1;
  *child_frame                 = *frame;
  child_frame->rax             = 0;
  child_frame->rsp             = child_rsp;

  u64 *ksp = (u64 *)child_frame;
  *(--ksp) = (u64)proc_fork_child_entry;

  for(int i = 0; i < 6; i++)
    *(--ksp) = 0;

  child->saved_rsp = (u64)ksp;
}

/** @brief Open the terminal as the files 0, 1 and 2, that children inherit. */
static void open_terminal(void)
{
  i64 tty = vfs_open("/dev/tty", O_RDWR);
  if(tty < 0)
    return;
  for(i64 fd = 0; fd <= 2; fd++)
    if(fd != tty)
      vfs_dup2(tty, fd);
  if(tty > 2)
    vfs_close(tty);
}

i64 proc_start_first(const char *path)
{
  proc_t *p       = proc_alloc();
  p->cr3          = vmm_create_address_space();
  p->kernel_stack = kmalloc(PROC_KERNEL_STACK);
  if(!p->cr3 || !p->kernel_stack)
    return -ENOMEM;
  p->kernel_stack_top = (u8 *)p->kernel_stack + PROC_KERNEL_STACK;
  p->pid              = next_pid++;
  p->pgid             = p->pid;
  p->sid              = p->pid;
  p->state            = PROC_STATE_RUNNING;
  current_proc        = p;
  vmm_switch(p->cr3);

  open_terminal();
  i64 fd = vfs_open(path, O_RDONLY);
  if(fd < 0)
    return fd;
  char *const argv[] = {(char *)path, NULL};
  char *const envp[] = {NULL};
  i64         ret    = proc_exec(path, fd, argv, envp);
  vfs_close(fd);
  if(ret < 0)
    return ret;

  const syscall_frame_t frame = {.rip = p->user_rip, .rflags = p->user_rflags};
  setup_child_stack(p, &frame, p->user_rsp);
  cpu_disable_interrupts();
  current_proc = NULL;
  proc_switch(p);
  return 0;
}

static i64 validate_thread(
    const proc_t *leader, u32 clone_flags, u64 ptid, u64 ctid, u64 tls
)
{
  if(leader->vfork_private_cr3)
    return -EBUSY;
  if((clone_flags & ALCOR_CLONE_SETTLS) && !vmm_is_user_ptr((void *)tls))
    return -EINVAL;
  if((clone_flags & ALCOR_CLONE_PARENT_SETTID) && !user_word_ok(ptid))
    return -EFAULT;
  if((clone_flags & (ALCOR_CLONE_CHILD_SETTID | ALCOR_CLONE_CHILD_CLEARTID)) &&
     !user_word_ok(ctid))
    return -EFAULT;
  return 0;
}

static bool
    setup_child_mm(proc_t *child, const proc_t *parent, u32 flags, u64 stack)
{
  const u32 vfork = ALCOR_CLONE_VM | ALCOR_CLONE_VFORK;
  if(flags & ALCOR_CLONE_THREAD) {
    child->cr3 = parent->cr3;
  } else if((flags & vfork) == vfork && stack && !parent->leader &&
            parent->thread_count == 1) {
    /* Reserve the private address space before suspending the parent. */
    child->vfork_private_cr3 = vmm_create_address_space();
    if(!child->vfork_private_cr3)
      return false;
    child->cr3 = parent->cr3;
  } else {
    child->cr3 = vmm_clone_address_space(parent->cr3);
  }
  return child->cr3 != 0;
}

i64 proc_clone(
    const syscall_frame_t *frame, u64 child_stack, u32 clone_flags, u64 ptid,
    u64 ctid, u64 tls
)
{
  proc_t *parent = current_proc;
  if(!parent)
    return -ESRCH;

  bool    thread = (clone_flags & ALCOR_CLONE_THREAD) != 0;
  proc_t *leader = proc_leader(parent);
  if(thread) {
    i64 rc = validate_thread(leader, clone_flags, ptid, ctid, tls);
    if(rc < 0)
      return rc;
  }

  proc_t *child = proc_alloc();
  if(!child) {
    console_print("[PROC] fork: no free process slot\n");
    return -EAGAIN;
  }

  child->kernel_stack = kmalloc(PROC_KERNEL_STACK);
  if(!child->kernel_stack) {
    child->state = PROC_STATE_FREE;
    return -ENOMEM;
  }
  if(!setup_child_mm(child, parent, clone_flags, child_stack)) {
    kfree(child->kernel_stack);
    child->state = PROC_STATE_FREE;
    return -ENOMEM;
  }
  child->kernel_stack_top =
      (void *)((u64)child->kernel_stack + PROC_KERNEL_STACK);

  child->pid        = next_pid++;
  child->parent_pid = thread ? 0 : parent->pid;
  child->pgid       = leader->pgid;
  child->sid        = leader->sid;
  fpu_save(&child->fpu);
  kstrncpy(child->name, parent->name, PROC_NAME_MAX);

  child->fs_base = parent->fs_base;

  if(thread) {
    child->leader = leader;
    leader->thread_count++;
    if(clone_flags & ALCOR_CLONE_SETTLS)
      child->fs_base = tls;
    if(clone_flags & ALCOR_CLONE_PARENT_SETTID)
      *(u32 *)ptid = (u32)child->pid;
    if(clone_flags & ALCOR_CLONE_CHILD_SETTID)
      *(u32 *)ctid = (u32)child->pid;
    if(clone_flags & ALCOR_CLONE_CHILD_CLEARTID)
      child->clear_child_tid = ctid;
  } else {
    child->elf_image = leader->elf_image;
    elf_image_retain(child->elf_image);
    kmemcpy(child->sig_actions, leader->sig_actions, sizeof child->sig_actions);
    child->program_break = leader->program_break;
    child->mmap_base     = leader->mmap_base;
    vfs_proc_inherit_fds(
        child->fds, child->fd_cloexec, leader->fds, leader->fd_cloexec
    );
    kstrncpy(child->cwd, leader->cwd, VFS_PATH_MAX);
  }
  kstrncpy(child->exe_path, parent->exe_path, PROC_EXE_PATH_MAX);
  child->exe_path[PROC_EXE_PATH_MAX - 1] = '\0';

  child->sig_mask = parent->sig_mask;

  setup_child_stack(child, frame, child_stack ? child_stack : frame->rsp);
  child->state = PROC_STATE_READY;

  if(clone_flags & ALCOR_CLONE_VFORK) {
    parent->vfork_waiting_for = child->pid;
    while(parent->vfork_waiting_for)
      proc_sleep(&parent->vfork_waiting_for, 0);
  }

  return (i64)child->pid;
}

i64 proc_fork(const void *syscall_frame)
{
  return proc_clone(syscall_frame, 0, 0, 0, 0, 0);
}

/** @brief Whether the argument @p pid of waitpid(2) means @p child. */
static bool waits_for(i64 pid, const proc_t *child)
{
  if(pid > 0)
    return child->pid == (u64)pid;
  if(pid == 0)
    return child->pgid == proc_leader(current_proc)->pgid;
  return pid == -1 || child->pgid == (u64)-pid;
}

i64 proc_waitpid(i64 pid, i32 *status, i32 options)
{
  const proc_t *parent = current_proc;
  if(!parent)
    return -1;

  for(;;) {
    bool found = false;
    for(int i = 0; i < PROC_MAX; i++) {
      proc_t *child = &proc_table[i];
      if(child->state == PROC_STATE_FREE || child->parent_pid != parent->pid ||
         !waits_for(pid, child))
        continue;

      found = true;
      if(child->state != PROC_STATE_ZOMBIE)
        continue;

      i64 child_pid = (i64)child->pid;
      if(status)
        *status = child->exit_code < 0 ? (i32)-child->exit_code
                                       : (i32)(child->exit_code & 0xFF) << 8;
      reap_child(child);
      return child_pid;
    }

    if(!found)
      return -ECHILD;
    if(options & WNOHANG)
      return 0;

    i64 ret = proc_wait(parent, 0);
    if(ret < 0)
      return ret;
  }
}
