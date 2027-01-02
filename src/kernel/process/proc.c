/**
 * @file src/kernel/process/proc.c
 * @brief Process lifecycle, scheduling, fork/exec/exit, and context switching.
 *
 * Each process owns a kernel stack, a user address space (cr3), and a saved
 * user context. The PIT preempts user code directly. Kernel code defers
 * scheduling until syscall return or an explicit blocking point.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/gdt.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/console.h>
#include <alcor2/drivers/mouse.h>
#include <alcor2/errno.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kbd.h>
#include <alcor2/kstdlib.h>
#include <alcor2/ktermios.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/elf.h>
#include <alcor2/proc/proc.h>
#include <alcor2/proc/signal.h>

#include <alcor2/sys/internal.h>
#include <alcor2/sys/user.h>

/* Single CPU: retire the outgoing thread's stack after switching away. */
static void *retired_stack;

/* Keys of the auxiliary vector. */
enum
{
  AT_NULL   = 0,
  AT_PHDR   = 3,
  AT_PHENT  = 4,
  AT_PHNUM  = 5,
  AT_PAGESZ = 6,
  AT_ENTRY  = 9,
  AT_UID    = 11,
  AT_EUID   = 12,
  AT_GID    = 13,
  AT_EGID   = 14,
};

/** @brief Page tables that a new stack can need, at most. */
#define STACK_TABLE_PAGES 4

/** @brief RFLAGS of a new program: interrupts on, and the bit always set. */
#define RFLAGS_START 0x202

static proc_t  proc_table[PROC_MAX];
static proc_t *current_proc = NULL;
static u64     next_pid     = 1;
/** @brief Set by proc_tick; syscall exit runs proc_schedule when true. */
static volatile bool need_resched = false;
/** @brief A process was woken since the last interrupt. */
static volatile bool woken = false;

/** @brief Current kernel stack for syscall entry. */
u64  current_kernel_rsp = 0;

void proc_init(void)
{
  /* Clear process table */
  for(int i = 0; i < PROC_MAX; i++) {
    proc_table[i].state = PROC_STATE_FREE;
    proc_table[i].pid   = 0;
  }
}

proc_t *proc_current(void)
{
  return current_proc;
}

static void proc_release_image(proc_t *p)
{
  elf_image_release(p->elf_image);
  p->elf_image = NULL;
}

static void *proc_alloc_zeroed_page(void)
{
  void *phys = pmm_alloc();
  if(phys)
    kzero(phys_to_virt((u64)phys), PAGE_SIZE);
  return phys;
}

static bool
    read_image_range(const elf_image_t *image, u8 *dest, u64 offset, u64 length)
{
  while(length) {
    u64 in_page = offset & (PAGE_SIZE - 1ULL);
    u64 chunk   = PAGE_SIZE - in_page;
    if(chunk > length)
      chunk = length;

    u64 phys;
    i64 rc = file_cache_get_page(
        image->file, image->mount_id, image->ino, offset - in_page,
        image->file_size, &phys
    );
    if(rc == -ENOMEM || rc == -EAGAIN) {
      if(vfs_file_ref_read_at(image->file, dest, chunk, offset) != (i64)chunk)
        return false;
    } else if(rc < 0) {
      return false;
    } else {
      kmemcpy(dest, (const u8 *)phys_to_virt(phys) + in_page, chunk);
    }
    dest += chunk;
    offset += chunk;
    length -= chunk;
  }
  return true;
}

/** @brief Whether a page of memory only holds aligned content of the file. */
static bool is_file_page(const elf_load_segment_t *seg, u64 page)
{
  return page >= seg->vaddr && page + PAGE_SIZE <= seg->vaddr + seg->filesz &&
         (seg->file_offset + (page - seg->vaddr)) % PAGE_SIZE == 0;
}

/**
 * @brief Get the page of an executable at address @p page.
 *
 * @param flags Set to the access that the segment allows.
 * @return Physical address, NULL if there is no segment there or on error.
 */
static void *load_image_page(const elf_image_t *image, u64 page, u64 *flags)
{
  void *phys = NULL;
  u64   end  = page + PAGE_SIZE;
  *flags     = VMM_USER;

  /* Adjacent segments can share a page. Leave gaps and BSS zeroed. */
  for(u16 i = 0; i < image->segment_count; i++) {
    const elf_load_segment_t *seg = &image->segments[i];
    if(end <= seg->vaddr || page >= seg->vaddr + seg->memsz)
      continue;

    u64 cached;
    if(is_file_page(seg, page) &&
       file_cache_get_page(
           image->file, image->mount_id, image->ino,
           seg->file_offset + (page - seg->vaddr), image->file_size, &cached
       ) == 0) {
      pmm_share((void *)cached);
      if(seg->flags & PF_W)
        *flags |= VMM_COW;
      return (void *)cached;
    }

    if(!phys) {
      phys = proc_alloc_zeroed_page();
      if(!phys)
        return NULL;
    }
    if(seg->flags & PF_W)
      *flags |= VMM_WRITE;

    u64 start = page > seg->vaddr ? page : seg->vaddr;
    u64 stop  = seg->vaddr + seg->filesz;
    if(stop > end)
      stop = end;
    if(start >= stop)
      continue;

    u8 *dest   = (u8 *)phys_to_virt((u64)phys) + (start - page);
    u64 offset = seg->file_offset + (start - seg->vaddr);
    if(!read_image_range(image, dest, offset, stop - start)) {
      pmm_free(phys);
      return NULL;
    }
  }
  return phys;
}

bool proc_handle_page_fault(u64 address, u64 error_code)
{
  if(!current_proc || (error_code & PF_ERROR_RESERVED))
    return false;
  if(vmm_handle_fault(address, error_code & PF_ERROR_WRITE))
    return true;
  if(error_code & PF_ERROR_PRESENT)
    return false;

  const proc_t *owner = proc_leader(current_proc);
  u64           page  = address & ~(PAGE_SIZE - 1ULL);
  u64           flags = VMM_USER | VMM_WRITE;
  void         *phys  = NULL;
  if(address >= USER_STACK_BASE && address < USER_STACK_TOP)
    phys = proc_alloc_zeroed_page();
  else if(owner->elf_image)
    phys = load_image_page(owner->elf_image, page, &flags);

  if(!phys)
    return false;
  /* Another thread can have loaded the page during a disk read. */
  bool mapped = vmm_get_phys(page) != 0;
  if(!mapped && vmm_map_in(owner->cr3, page, (u64)phys, flags))
    return true;

  pmm_free(phys);
  return mapped;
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
     * fs_base, fd_cloexec, kbd_*_len, ...) is correctly zero from kzero. */
    vfs_proc_init_fds(p->fds);
    kstrncpy(p->cwd, "/", 2);
    ktermios_init_default(&p->termios);

    return p;
  }
  return NULL;
}

/* A vfork child must never clear or reap the caller's page tables. */
static void detach_vfork_mm(proc_t *p)
{
  if(p->vfork_private_cr3) {
    p->cr3               = p->vfork_private_cr3;
    p->vfork_private_cr3 = 0;
    vmm_switch(p->cr3);
  }
}

static int count_strings(char *const strings[], u64 *bytes)
{
  int count = 0;
  for(; strings[count]; count++)
    *bytes += kstrlen(strings[count]) + 1;
  return count;
}

/** @brief Copy strings to @p *text and their addresses to @p slot. */
static u64 *put_strings(u64 *slot, char **text, char *const strings[])
{
  for(int i = 0; strings[i]; i++) {
    u64 size = kstrlen(strings[i]) + 1;
    kmemcpy(*text, strings[i], size);
    *slot++ = (u64)*text;
    *text += size;
  }
  *slot++ = 0;
  return slot;
}

/** @brief What the stack of a new program holds (System V AMD64 ABI). */
typedef struct
{
  int argc;
  u64 text;  /**< Address of the strings, at the top. */
  u64 start; /**< Address of argc, then argv, envp and the auxiliary vector. */
} start_stack_t;

static start_stack_t
    measure_stack(char *const argv[], char *const envp[], u64 auxv_size)
{
  u64 bytes = 0;
  int argc  = count_strings(argv, &bytes);
  int envc  = count_strings(envp, &bytes);
  u64 slots = (u64)argc + (u64)envc + 3; /* argc and two NULL */
  u64 text  = USER_STACK_TOP - bytes;
  u64 start = (text - slots * sizeof(u64) - auxv_size) & ~0xFULL;
  return (start_stack_t) {.argc = argc, .text = text, .start = start};
}

/**
 * @brief Replace the memory of the current process with a program.
 *
 * Fails only before the old program is gone.
 */
static i64 load_program(
    proc_t *p, const char *path, i64 fd, char *const argv[], char *const envp[]
)
{
  elf_info_t   info;
  elf_image_t *image;
  i64          ret = elf_load(fd, &info, &image);
  if(ret < 0)
    return ret;

  const u64 auxv[] = {
      AT_PHDR,   info.phdr,  AT_PHENT, sizeof(Elf64_Phdr),
      AT_PHNUM,  info.phnum, AT_ENTRY, info.entry,
      AT_PAGESZ, PAGE_SIZE,  AT_UID,   0,
      AT_EUID,   0,          AT_GID,   0,
      AT_EGID,   0,          AT_NULL,  0,
  };
  start_stack_t stack = measure_stack(argv, envp, sizeof(auxv));
  u64           base  = page_align_down(stack.start);
  u64           pages = (USER_STACK_TOP - base) / PAGE_SIZE;
  if(pages + STACK_TABLE_PAGES > pmm_get_free() / PAGE_SIZE) {
    elf_image_release(image);
    return -ENOMEM;
  }

  if(p->vfork_private_cr3)
    detach_vfork_mm(p);
  else
    vmm_clear_user_mappings(p->cr3);
  proc_release_image(p);
  p->elf_image = image;

  (void)vmm_map_range_alloc(base, pages, VMM_WRITE | VMM_USER);
  u64  *slot = (u64 *)stack.start;
  char *text = (char *)stack.text;
  *slot++    = (u64)stack.argc;
  slot       = put_strings(slot, &text, argv);
  slot       = put_strings(slot, &text, envp);
  kmemcpy(slot, auxv, sizeof(auxv));

  p->program_break = page_align_up(info.end);
  p->mmap_base     = USER_MMAP_BASE;
  p->user_rip      = info.entry;
  p->user_rsp      = stack.start;
  p->user_rflags   = RFLAGS_START;
  kstrncpy(p->name, path, PROC_NAME_MAX);
  kstrncpy(p->exe_path, path, PROC_EXE_PATH_MAX);
  return 0;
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
  kzero(&p->termios, sizeof(p->termios)); /* not concerned by Ctrl-C */

  /* context_switch pops six registers, then returns to the body. */
  u64 *ksp = (u64 *)p->kernel_stack_top - 8;
  kzero(ksp, 8 * sizeof(u64));
  ksp[6]       = (u64)body;
  p->saved_rsp = (u64)ksp;
  p->state     = PROC_STATE_READY;
  return true;
}

static void proc_vfork_wake_parent(const proc_t *child);

i64 proc_exec(const char *path, i64 fd, char *const argv[], char *const envp[])
{
  proc_t *p = current_proc;
  if(p->leader || p->thread_count > 1)
    return -EBUSY;
  i64 ret = load_program(p, path, fd, argv, envp);
  if(ret < 0)
    return ret;

  /* These addresses were in the old program. */
  p->clear_child_tid = 0;
  p->fs_base         = 0;
  cpu_set_fs_base(0);
  fpu_state_init(&p->fpu);
  fpu_restore(&p->fpu);
  for(int i = 1; i < NSIG; i++)
    if(p->sig_actions[i].sa_handler != SIG_IGN)
      p->sig_actions[i] = (k_sigaction_t) {.sa_handler = SIG_DFL};
  p->kbd_edit_len  = 0;
  p->kbd_ready_len = 0;

  vfs_proc_close_cloexec_fds();
  proc_vfork_wake_parent(p);
  return 0;
}

static void proc_vfork_wake_parent(const proc_t *child)
{
  proc_t *parent = proc_get(child->parent_pid);
  if(!parent || parent->vfork_waiting_for != child->pid)
    return;
  parent->vfork_waiting_for = 0;
  proc_wakeup(&parent->vfork_waiting_for);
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
    if(retired_stack)
      kfree(retired_stack);
    retired_stack = p->kernel_stack;
    p->state      = PROC_STATE_FREE;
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
  detach_vfork_mm(p);
  proc_vfork_wake_parent(p);
  p->exit_code = code;

  /* Reset transient input modes so a crashed app can't leave them on for the
   * shell. Layout is left as-is (the user may have set it on purpose). */
  kbd_set_release_events(false);
  mouse_set_relative(false);
  pit_reset_fast();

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

void proc_tick(void)
{
  need_resched = true;
  u64 now      = pit_get_ns();
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_BLOCKED && p->wake_at && now >= p->wake_at)
      p->state = PROC_STATE_READY;
  }
}

const char *proc_name(const proc_t *p)
{
  return p ? p->name : "(none)";
}

static i64 sleep_on(const void *channel, u64 deadline, bool locked)
{
  proc_t *p = current_proc;
  if(deadline && pit_get_ns() >= deadline)
    return -ETIMEDOUT;
  p->wait_channel = channel;
  p->wake_at      = deadline;
  p->wait_locked  = locked;
  p->state        = PROC_STATE_BLOCKED;
  proc_schedule();
  cpu_disable_interrupts();
  p->wait_channel = NULL;
  p->wake_at      = 0;
  p->wait_locked  = false;
  return deadline && pit_get_ns() >= deadline ? -ETIMEDOUT : 0;
}

i64 proc_sleep(const void *channel, u64 deadline)
{
  return sleep_on(channel, deadline, true);
}

i64 proc_wait(const void *channel, u64 deadline)
{
  if(proc_has_signal(current_proc))
    return -ERESTART;
  i64 ret = sleep_on(channel, deadline, false);
  return proc_has_signal(current_proc) ? -ERESTART : ret;
}

void proc_wakeup(const void *channel)
{
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_BLOCKED && p->wait_channel == channel) {
      p->state = PROC_STATE_READY;
      woken    = true;
    }
  }
}

static volatile u32 io_events;

void                proc_io_event(void)
{
  io_events = io_events + 1;
  proc_wakeup((const void *)&io_events);
}

u32 proc_io_events(void)
{
  return io_events;
}

i64 proc_wait_io(u32 seen, u64 deadline)
{
  i64 ret = 0;
  cpu_disable_interrupts();
  if(io_events == seen)
    ret = proc_wait((const void *)&io_events, deadline);
  cpu_enable_interrupts();
  return ret;
}

bool proc_interrupt(u8 byte)
{
  bool sent = false;
  for(int i = 0; i < PROC_MAX; i++) {
    const proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE ||
       p->leader || !(p->termios.c_lflag & KTERM_ISIG) || byte == 0)
      continue;
    int signum = byte == p->termios.c_cc[KTERM_VINTR]   ? SIGINT
                 : byte == p->termios.c_cc[KTERM_VQUIT] ? SIGQUIT
                                                        : 0;
    if(signum) {
      proc_signal(p->pid, signum);
      sent = true;
    }
  }
  return sent;
}

void proc_irq_return(void)
{
  if(woken)
    need_resched = true; /* do not keep a device waiting until the next tick */
  woken = false;
  proc_check_resched();

  int signum = current_proc ? proc_fatal_signal(current_proc) : 0;
  if(signum)
    proc_exit_group(-signum);
}

void proc_check_resched(void)
{
  if(need_resched) {
    need_resched = false;
    proc_schedule();
  }
}

void proc_schedule(void)
{
  cpu_disable_interrupts();

  if(retired_stack &&
     (!current_proc || retired_stack != current_proc->kernel_stack)) {
    kfree(retired_stack);
    retired_stack = NULL;
  }
  /* Find next ready process */
  proc_t *next = NULL;

  /* Simple round-robin: start from current+1 */
  int start = current_proc ? (int)(current_proc - proc_table) : -1;

  for(int i = 1; i <= PROC_MAX; i++) {
    int idx = (start + i) % PROC_MAX;
    /* In C, % of negative numbers is negative, but start+i >= 0 because
     * start>=-1 and i>=1 */
    if(proc_table[idx].state == PROC_STATE_READY) {
      next = &proc_table[idx];
      break;
    }
  }

  if(!next) {
    /* If the current process is still runnable (just yielding cooperatively),
     * let it keep running - no context switch needed. */
    if(current_proc && current_proc->state == PROC_STATE_RUNNING) {
      cpu_enable_interrupts();
      return;
    }

    /* All procs blocked: HLT until an IRQ fires, then re-scan for READY.
     * IRQs (timer, keyboard, ATA completion) can flip a process to READY by
     * waking a sleeper. */
    for(;;) {
      cpu_enable_interrupts();
      __asm__ volatile("hlt");
      cpu_disable_interrupts();

      for(int i = 0; i < PROC_MAX; i++) {
        if(proc_table[i].state == PROC_STATE_READY) {
          proc_switch(&proc_table[i]);
          return;
        }
      }
    }
  }

  proc_switch(next);
}

/* In context.asm. The registers are on the stacks. */
extern void context_switch(u64 *old_rsp, u64 new_rsp);
extern void context_switch_first(u64 new_rsp);

/* Address space, kernel stack, TLS and FPU state, then the registers. */
void proc_switch(proc_t *next)
{
  if(next == current_proc) {
    next->state = PROC_STATE_RUNNING;
    cpu_enable_interrupts();
    return;
  }

  proc_t *prev = current_proc;

  if(prev) {
    prev->fs_base = cpu_get_fs_base();
    fpu_save(&prev->fpu);
  }

  if(prev && prev->state == PROC_STATE_RUNNING) {
    prev->state = PROC_STATE_READY;
  }
  next->state  = PROC_STATE_RUNNING;
  current_proc = next;

  tss_set_rsp0((u64)next->kernel_stack_top);
  current_kernel_rsp = (u64)next->kernel_stack_top;

  if(!prev || prev->cr3 != next->cr3)
    vmm_switch(next->cr3);
  fpu_restore(&next->fpu);

  /* Even when it is 0: the next process must not see the one of the last. */
  cpu_set_fs_base(next->fs_base);
  if(prev)
    context_switch(&prev->saved_rsp, next->saved_rsp);
  else
    context_switch_first(next->saved_rsp);

  cpu_enable_interrupts();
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
  tss_set_rsp0((u64)p->kernel_stack_top);
  current_kernel_rsp = (u64)p->kernel_stack_top;
  cpu_disable_interrupts();
  context_switch_first(p->saved_rsp);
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

  kmemcpy(&child->termios, &parent->termios, sizeof(child->termios));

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
