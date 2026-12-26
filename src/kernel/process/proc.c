/**
 * @file src/kernel/process/proc.c
 * @brief Process lifecycle, scheduling, fork/exec/exit, and context switching.
 *
 * Each process owns a kernel stack, a user address space (cr3), and a saved
 * user context. The round-robin scheduler runs at syscall boundaries; the PIT
 * timer sets a preemption flag that is checked on every syscall return.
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

/** @brief POSIX @c clone flag: parent blocks until child @c execve or @c _exit.
 * musl @c posix_spawn relies on this so the parent does not run concurrently
 * with the child in the critical region before exec (avoids pipe sync
 * deadlocks).
 */
#define ALCOR_CLONE_VFORK 0x00004000u

enum
{
  PF_ERROR_PRESENT  = 1 << 0,
  PF_ERROR_RESERVED = 1 << 3,

  AUXV_AT_NULL   = 0,
  AUXV_AT_PHDR   = 3,
  AUXV_AT_PHENT  = 4,
  AUXV_AT_PHNUM  = 5,
  AUXV_AT_PAGESZ = 6,
  AUXV_AT_ENTRY  = 9,
  AUXV_AT_UID    = 11,
  AUXV_AT_EUID   = 12,
  AUXV_AT_GID    = 13,
  AUXV_AT_EGID   = 14,

  AUXV_BASE_ENTRIES = 7,
  AUXV_PHDR_ENTRIES = 3,
};

static proc_t  proc_table[PROC_MAX];
static proc_t *current_proc = NULL;
static u64     next_pid     = 1;
/** @brief Set by proc_tick; syscall exit runs proc_schedule when true. */
static volatile bool need_resched = false;

/** @brief Current kernel stack for syscall entry. */
u64 current_kernel_rsp = 0;
/** @brief Current process CR3 for address space switching. */
u64 current_proc_cr3 = 0;

/**
 * @brief Initialize the process subsystem.
 *
 * Clears the process table and sets all process slots to FREE state.
 */
void proc_init(void)
{
  /* Clear process table */
  for(int i = 0; i < PROC_MAX; i++) {
    proc_table[i].state = PROC_STATE_FREE;
    proc_table[i].pid   = 0;
  }
}

/**
 * @brief Get the currently running process.
 * @return Pointer to current process, or NULL if none.
 */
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

static bool proc_map_zero_page(proc_t *p, u64 page)
{
  void *phys = proc_alloc_zeroed_page();
  if(!phys)
    return false;
  if(!vmm_map_in(p->cr3, page, (u64)phys, VMM_WRITE | VMM_USER)) {
    pmm_free(phys);
    return false;
  }
  return true;
}

bool proc_handle_page_fault(u64 address, u64 error_code)
{
  if(!current_proc || (error_code & (PF_ERROR_PRESENT | PF_ERROR_RESERVED)))
    return false;

  proc_t *p       = current_proc;
  u64     page     = address & ~(PAGE_SIZE - 1ULL);
  u64     page_end = page + PAGE_SIZE;
  if(address >= USER_STACK_BASE && address < USER_STACK_TOP)
    return proc_map_zero_page(p, page);

  elf_image_t *image = p->elf_image;
  if(!image)
    return false;
  bool         in_image = false;

  for(u16 i = 0; i < image->segment_count; i++) {
    const elf_load_segment_t *segment = &image->segments[i];
    u64 segment_start                 = segment->vaddr & ~(PAGE_SIZE - 1ULL);
    u64 segment_end =
        (segment->vaddr + segment->memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1ULL);
    if(page < segment_start || page >= segment_end)
      continue;
    in_image = true;
    break;
  }
  if(!in_image)
    return false;

  void *phys = proc_alloc_zeroed_page();
  if(!phys)
    return false;
  u8 *page_data = (u8 *)phys_to_virt((u64)phys);

  for(u16 i = 0; i < image->segment_count; i++) {
    const elf_load_segment_t *segment  = &image->segments[i];
    u64                       file_end = segment->vaddr + segment->filesz;
    u64 copy_start = page > segment->vaddr ? page : segment->vaddr;
    u64 copy_end   = page_end < file_end ? page_end : file_end;
    if(copy_start >= copy_end)
      continue;

    u64 source_offset = segment->file_offset + (copy_start - segment->vaddr);
    u64 dest_offset   = copy_start - page;
    u64 remaining     = copy_end - copy_start;
    while(remaining) {
      u64 cached_offset = source_offset & ~(PAGE_SIZE - 1ULL);
      u64 in_page       = source_offset & (PAGE_SIZE - 1ULL);
      u64 chunk         = PAGE_SIZE - in_page;
      if(chunk > remaining)
        chunk = remaining;
      u64 cached_phys;
      i64 cache_result = file_cache_get_page(
          image->file, image->mount_id, image->ino, cached_offset,
          image->file_size, &cached_phys
      );
      if(cache_result < 0) {
        if(cache_result != -ENOMEM && cache_result != -EAGAIN)
          goto page_load_failed;
        i64 bytes = vfs_file_ref_read_at(
            image->file, page_data + dest_offset, chunk, source_offset
        );
        if(bytes != (i64)chunk)
          goto page_load_failed;
      } else {
        kmemcpy(
            page_data + dest_offset,
            (const u8 *)phys_to_virt(cached_phys) + in_page, chunk
        );
      }
      source_offset += chunk;
      dest_offset += chunk;
      remaining -= chunk;
    }
  }

  if(!vmm_map_in(p->cr3, page, (u64)phys, VMM_WRITE | VMM_USER)) {
    goto page_load_failed;
  }
  return true;

page_load_failed:
  pmm_free(phys);
  return false;
}

/**
 * @brief FXSAVE area filled at boot after FPU init — baseline for future
 *        per-process FPU on fork/switch (see cpu_enable_sse).
 */
static u8 g_default_fpu_state[512] __attribute__((aligned(16)));

void      proc_capture_default_fpu(void)
{
  __asm__ volatile("fxsave (%0)" ::"r"(g_default_fpu_state) : "memory");
}

/**
 * @brief Map a live proc_t* to its fixed slot in proc_table.
 */
int proc_table_index(const proc_t *p)
{
  if(!p)
    return -1;
  for(unsigned i = 0; i < PROC_MAX; i++) {
    if(&proc_table[i] == p)
      return (int)i;
  }
  return -1;
}

/**
 * @brief Get process by PID.
 * @param pid Process ID to find.
 * @return Pointer to process, or NULL if not found.
 */
proc_t *proc_get(u64 pid)
{
  for(int i = 0; i < PROC_MAX; i++) {
    if(proc_table[i].pid == pid && proc_table[i].state != PROC_STATE_FREE) {
      return &proc_table[i];
    }
  }
  return NULL;
}

void proc_signal_broadcast(int signum)
{
  for(int i = 0; i < PROC_MAX; i++) {
    const proc_t *p = &proc_table[i];
    if(p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE)
      continue;
    proc_signal(p->pid, signum);
  }
}

/**
 * @brief Allocate a free process slot from the process table.
 *
 * The slot is fully zeroed before any non-zero defaults are installed.
 * Going through @c kzero rather than field-by-field resets means a stale
 * @c sig_actions handler, @c sig_pending bit, etc. from a previously
 * reaped occupant cannot survive into the new process — and any future
 * field added to @c proc_t inherits the right "blank" default for free.
 *
 * @return Pointer to free process slot, or NULL if table is full.
 */
static proc_t *proc_alloc(void)
{
  for(int i = 0; i < PROC_MAX; i++) {
    proc_t *p = &proc_table[i];
    if(p->state != PROC_STATE_FREE)
      continue;

    kzero(p, sizeof *p);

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

/**
 * @brief Push a string onto user stack and return the new stack pointer.
 *
 * Must be called while in the process's address space.
 * The string is copied with null terminator and the stack pointer is aligned to
 * 8 bytes.
 *
 * @param sp Current stack pointer.
 * @param str String to push (null-terminated).
 * @return New stack pointer after pushing the string.
 */
static u64 push_string(u64 sp, const char *str)
{
  u64 len = 0;
  while(str[len])
    len++;
  len++; /* Include null terminator */

  sp -= len;
  sp &= ALIGN_8_MASK; /* Align to 8 bytes */

  char *dst = (char *)sp;
  for(u64 i = 0; i < len; i++) {
    dst[i] = str[i];
  }

  return sp;
}

static u64 proc_push_u64(u64 sp, u64 value)
{
  sp -= sizeof(u64);
  *(u64 *)sp = value;
  return sp;
}

static u64 proc_push_auxv(u64 sp, u64 type, u64 value)
{
  return proc_push_u64(proc_push_u64(sp, value), type);
}

static bool proc_initial_stack_pages(
    const char *name, char *const argv[], char *const envp[], bool has_phdr,
    int *argc_out, int *envc_out, u64 *pages_out
)
{
  int argc = 0;
  if(argv) {
    while(argc < PROC_MAX_ARGV && argv[argc])
      argc++;
  }
  if(argc == 0)
    argc = 1;

  int envc = 0;
  if(envp) {
    while(envc < PROC_MAX_ARGV && envp[envc])
      envc++;
  }

  u64 string_bytes = 0;
  if(argv && argv[0]) {
    for(int i = 0; i < argc; i++) {
      u64 len = kstrlen(argv[i]) + 1;
      if(len > PROC_USER_STACK - string_bytes)
        return false;
      string_bytes += len;
    }
  } else {
    u64 len = kstrlen(name) + 1;
    if(len > PROC_USER_STACK)
      return false;
    string_bytes = len;
  }
  for(int i = 0; i < envc; i++) {
    u64 len = kstrlen(envp[i]) + 1;
    if(len > PROC_USER_STACK - string_bytes)
      return false;
    string_bytes += len;
  }

  u64 string_count = (argv && argv[0] ? argc : 1) + envc;
  u64 auxv_entries =
      AUXV_BASE_ENTRIES + (has_phdr ? AUXV_PHDR_ENTRIES : 0);
  u64 padding_bytes = string_count * (sizeof(u64) - 1) + 15;
  u64 pointer_count = (u64)argc + envc + 3;
  u64 auxv_bytes    = auxv_entries * 2 * sizeof(u64);
  u64 overhead = padding_bytes + pointer_count * sizeof(u64) + auxv_bytes;
  if(overhead > PROC_USER_STACK ||
     string_bytes > PROC_USER_STACK - overhead)
    return false;

  u64 pages = (string_bytes + overhead + PAGE_SIZE - 1) / PAGE_SIZE;
  /* Leave one page for early stack growth. */
  if(pages < 2)
    pages = 2;
  else if(pages < PROC_USER_STACK / PAGE_SIZE)
    pages++;

  *argc_out = argc;
  *envc_out = envc;
  *pages_out = pages;
  return true;
}

/**
 * @brief Create a new process from an ELF binary.
 *
 * Allocates a process slot, sets up the address space, loads the ELF,
 * and prepares it for scheduling.
 *
 * @param name     Process name.
 * @param elf_data Pointer to ELF file data.
 * @param elf_size Size of the ELF data in bytes.
 * @param argv     Null-terminated argument array.
 * @return PID of the new process, or 0 on failure.
 */
/* Allocate a user stack and load an ELF into @p p's address space, then
 * build the System V AMD64 startup stack (argc / argv / envp / auxv) and
 * populate p->user_*, p->program_break, p->heap_break, p->mmap_base.
 *
 * Caller invariant: @p p->cr3 is allocated and (for execve) the user-space
 * portion has already been cleared.
 *
 * Returns 0 on success, -errno on failure with no partial state left in @p p
 * other than possibly-mapped stack pages (the caller decides how to recover).
 */
static int proc_setup_image(
    proc_t *p, const char *name, const void *elf_data, u64 elf_size, i64 elf_fd,
    char *const argv[], char *const envp[]
)
{
  u64 stack_top = USER_STACK_TOP;
  p->user_stack     = (void *)USER_STACK_BASE;
  p->user_stack_top = (void *)stack_top;

  u64 old_cr3 = vmm_get_current_pml4();
  vmm_switch(p->cr3);

  elf_info_t   elf_info;
  elf_image_t *elf_image = NULL;
  int elf_result = (elf_fd >= 0) ? elf_load_fd(elf_fd, &elf_info, &elf_image)
                                 : elf_load(elf_data, elf_size, &elf_info);
  if(elf_result != 0) {
    vmm_switch(old_cr3);
    return -ENOEXEC;
  }
  p->elf_image = elf_image;
  i64 setup_error = -E2BIG;

  int argc;
  int envc;
  u64 stack_pages;
  if(!proc_initial_stack_pages(
         name, argv, envp, elf_info.phdr != 0, &argc, &envc, &stack_pages
     ))
    goto setup_failed;

  void *user_stack_phys = pmm_alloc_pages(stack_pages);
  if(!user_stack_phys) {
    setup_error = -ENOMEM;
    goto setup_failed;
  }
  u64 stack_map_base = stack_top - stack_pages * PAGE_SIZE;
  for(u64 off = 0; off < stack_pages * PAGE_SIZE; off += PAGE_SIZE) {
    vmm_map_in(
        p->cr3, stack_map_base + off, (u64)user_stack_phys + off,
        VMM_PRESENT | VMM_WRITE | VMM_USER
    );
  }

  u64 sp = stack_top;

  u64 arg_ptrs[PROC_MAX_ARGV];
  if(argv && argv[0]) {
    for(int i = argc - 1; i >= 0; i--) {
      sp          = push_string(sp, argv[i]);
      arg_ptrs[i] = sp;
    }
  } else {
    sp          = push_string(sp, name);
    arg_ptrs[0] = sp;
  }

  u64 env_ptrs[PROC_MAX_ARGV];
  if(envp) {
    for(int i = 0; i < envc; i++) {
      sp             = push_string(sp, envp[i]);
      env_ptrs[i]    = sp;
    }
  }

  sp &= ALIGN_16_MASK;

  /* Push auxv entries in reverse order because the stack grows downward. */
  sp = proc_push_auxv(sp, AUXV_AT_NULL, 0);
  sp = proc_push_auxv(sp, AUXV_AT_EGID, 0);
  sp = proc_push_auxv(sp, AUXV_AT_GID, 0);
  sp = proc_push_auxv(sp, AUXV_AT_EUID, 0);
  sp = proc_push_auxv(sp, AUXV_AT_UID, 0);
  sp = proc_push_auxv(sp, AUXV_AT_ENTRY, elf_info.entry);
  sp = proc_push_auxv(sp, AUXV_AT_PAGESZ, PAGE_SIZE);
  if(elf_info.phdr) {
    sp = proc_push_auxv(sp, AUXV_AT_PHNUM, elf_info.phnum);
    sp = proc_push_auxv(sp, AUXV_AT_PHENT, elf_info.phent);
    sp = proc_push_auxv(sp, AUXV_AT_PHDR, elf_info.phdr);
  }

  sp = proc_push_u64(sp, 0);
  for(int i = envc - 1; i >= 0; i--) {
    sp = proc_push_u64(sp, env_ptrs[i]);
  }

  sp = proc_push_u64(sp, 0);

  for(int i = argc - 1; i >= 0; i--) {
    sp = proc_push_u64(sp, arg_ptrs[i]);
  }

  sp = proc_push_u64(sp, (u64)argc);

  vmm_switch(old_cr3);

  u64 elf_end_aligned = (elf_info.end + 0xFFF) & ALIGN_16_MASK;
  p->program_break    = elf_end_aligned;
  p->heap_break       = USER_HEAP_START;
  p->mmap_base        = USER_MMAP_BASE;

  p->user_rip    = elf_info.entry;
  p->user_rsp    = sp;
  p->user_rflags = 0x202; /* IF enabled */

  return 0;

setup_failed:
  proc_release_image(p);
  vmm_switch(old_cr3);
  return setup_error;
}

/**
 * @brief Common path: allocate slot, load ELF from memory buffer or open fd.
 *
 * Memory image: @p elf_size > 0 and @p elf_fd < 0. File image: @p elf_fd >= 0.
 */
static u64 proc_create_inner(
    const char *name, const void *elf_data, u64 elf_size, i64 elf_fd,
    char *const argv[], char *const envp[]
)
{
  proc_t *p = proc_alloc();
  if(!p) {
    console_print("[PROC] No free process slots\n");
    return 0;
  }

  p->cr3 = vmm_create_address_space();
  if(!p->cr3) {
    console_print("[PROC] Failed to create address space\n");
    return 0;
  }

  p->kernel_stack = kmalloc(PROC_KERNEL_STACK);
  if(!p->kernel_stack) {
    vmm_destroy_user_mappings(p->cr3);
    console_print("[PROC] Failed to allocate kernel stack\n");
    return 0;
  }
  p->kernel_stack_top = (void *)((u64)p->kernel_stack + PROC_KERNEL_STACK);

  if(proc_setup_image(p, name, elf_data, elf_size, elf_fd, argv, envp) < 0) {
    kfree(p->kernel_stack);
    vmm_destroy_user_mappings(p->cr3);
    console_print("[PROC] Failed to load image\n");
    return 0;
  }

  p->pid        = next_pid++;
  p->parent_pid = current_proc ? current_proc->pid : 0;
  kstrncpy(p->name, name, PROC_NAME_MAX);
  p->state             = PROC_STATE_READY;
  p->exit_code         = 0;
  p->waiting_for_pid   = 0;
  p->vfork_waiting_for = 0;
  p->fs_base           = 0;

  u64 *ksp = (u64 *)p->kernel_stack_top;

  /* Build iretq frame on kernel stack */
  *(--ksp) = 0x3B;           /* SS (user data | RPL 3) */
  *(--ksp) = p->user_rsp;    /* RSP */
  *(--ksp) = p->user_rflags; /* RFLAGS */
  *(--ksp) = 0x43;           /* CS (user code | RPL 3) */
  *(--ksp) = p->user_rip;    /* RIP */

  /* Return address for after context_switch pops and rets */
  *(--ksp) = (u64)proc_enter_first_time;

  /* Callee-saved registers for context_switch (order: rbp, rbx, r12, r13, r14,
   * r15) */
  /* context_switch pops: r15, r14, r13, r12, rbx, rbp then ret */
  *(--ksp) = 0; /* rbp - popped last */
  *(--ksp) = 0; /* rbx */
  *(--ksp) = 0; /* r12 */
  *(--ksp) = 0; /* r13 */
  *(--ksp) = 0; /* r14 */
  *(--ksp) = 0; /* r15 - popped first */

  p->saved_rsp = (u64)ksp;

  return p->pid;
}

u64 proc_create_mem(
    const char *name, const void *elf_data, u64 elf_size, char *const argv[],
    char *const envp[]
)
{
  return proc_create_inner(name, elf_data, elf_size, -1, argv, envp);
}

/**
 * @brief External assembly entry point for new processes.
 *
 * Defined in proc.asm. This function performs the initial iretq to enter user
 * mode for newly created processes.
 */
extern void proc_enter_first_time(void);

static void proc_vfork_wake_parent(const proc_t *child);

i64         proc_exec_replace_image(
            proc_t *p, const char *name, i64 elf_fd, char *const argv[],
            char *const envp[]
        )
{
  /* We are running on @p p (this is its syscall handler), so p->cr3 IS the
   * current cr3. Wipe the user-space portion before loading the new image. */
  proc_release_image(p);
  vmm_clear_user_mappings(p->cr3);

  int rc = proc_setup_image(p, name, NULL, 0, elf_fd, argv, envp);
  if(rc < 0)
    return rc;

  /* Old TLS base pointed into the previous address space. Mappings are gone,
   * but %fs MSR is not cleared by loading a new ELF — keep proc_t in sync
   * and let context switch install 0 until arch_prctl(SET_FS) runs.
   *
   * execve returns on the same CPU without context_switch, so clear the MSR
   * now; otherwise the next %fs-relative access uses a stale linear address. */
  p->fs_base = 0;
  cpu_set_fs_base(0);

  kstrncpy(p->name, name, PROC_NAME_MAX);
  kstrncpy(p->exe_path, name, PROC_EXE_PATH_MAX);
  p->exe_path[PROC_EXE_PATH_MAX - 1] = '\0';

  /* POSIX execve: reset every caught signal to SIG_DFL. SIG_IGN stays IGN.
   * Without this, a stale handler from the old image points into freed user
   * memory — first signal delivery faults and the new image dies. */
  for(int i = 1; i < NSIG; i++) {
    if(p->sig_actions[i].sa_handler != SIG_IGN) {
      p->sig_actions[i].sa_handler  = SIG_DFL;
      p->sig_actions[i].sa_flags    = 0;
      p->sig_actions[i].sa_mask     = 0;
      p->sig_actions[i].sa_restorer = 0;
    }
  }
  p->kbd_edit_len  = 0;
  p->kbd_ready_len = 0;
  return 0;
}

/** Wake parent blocked in CLONE_VFORK after @p child exec'd or is exiting. */
static void proc_vfork_wake_parent(const proc_t *child)
{
  if(!child)
    return;
  proc_t *parent = proc_get(child->parent_pid);
  if(!parent || parent->vfork_waiting_for != child->pid)
    return;
  parent->vfork_waiting_for = 0;
  if(parent->state == PROC_STATE_BLOCKED)
    parent->state = PROC_STATE_READY;
}

/**
 * @brief Called by sys_execve after exec succeeds and cloexec fds are closed.
 *
 * Wakes a parent that blocked in CLONE_VFORK. Must be called AFTER
 * vfs_proc_close_cloexec_fds() so the parent's errpipe read gets EOF.
 */
void proc_notify_exec(const proc_t *p)
{
  proc_vfork_wake_parent(p);
}

/**
 * @brief Exit the current process with the given exit code.
 *
 * Marks the process as PROC_STATE_ZOMBIE, wakes up the parent if waiting,
 * and schedules another process. Never returns.
 *
 * @param code Exit code (typically 0 for success, non-zero for error).
 */
void proc_exit(i64 code)
{
  proc_t *p = current_proc;
  if(!p) {
    console_print("[PROC] No current process to exit!\n");
    for(;;)
      cpu_halt();
  }

  proc_vfork_wake_parent(p);
  p->exit_code = code;

  /* Reset transient input modes so a crashed app can't leave them on for the
   * shell. Layout is left as-is (the user may have set it on purpose). */
  kbd_set_release_events(false);
  mouse_set_relative(false);
  pit_reset_fast();

  vfs_proc_release_fds(p->fds);
  proc_release_image(p);
  p->state     = PROC_STATE_ZOMBIE;

  /* Reparent children to init (PID 1) */
  for(int i = 0; i < PROC_MAX; i++) {
    if(proc_table[i].state != PROC_STATE_FREE &&
       proc_table[i].parent_pid == p->pid) {
      proc_table[i].parent_pid = 1;
    }
  }

  /* Notify parent via SIGCHLD and wake it if blocked in waitpid */
  proc_t *parent = proc_get(p->parent_pid);
  if(parent) {
    proc_signal(p->parent_pid, SIGCHLD);
    if(parent->state == PROC_STATE_BLOCKED &&
       (parent->waiting_for_pid == p->pid || parent->waiting_for_pid == 0)) {
      parent->state = PROC_STATE_READY;
    }
  }

  /* Schedule another process */
  proc_schedule();

  /* Should never reach here */
  for(;;)
    cpu_halt();
}

/**
 * @brief Wait for a specific child process to exit.
 *
 * If the child is already a zombie, immediately returns its exit code.
 * Otherwise blocks the current process until the child exits.
 *
 * @param pid Child process ID to wait for.
 * @return Child's exit code on success, -1 on error.
 */
i64 proc_wait(u64 pid)
{
  proc_t *child = proc_get(pid);
  if(!child) {
    return -1;
  }

  /* If child is already zombie, get exit code and free */
  if(child->state == PROC_STATE_ZOMBIE) {
    i64 code = child->exit_code;
    proc_release_image(child);
    child->state     = PROC_STATE_FREE;
    vmm_destroy_user_mappings(child->cr3);
    kfree(child->kernel_stack);
    return code;
  }

  /* Block until child exits */
  current_proc->state           = PROC_STATE_BLOCKED;
  current_proc->waiting_for_pid = pid;

  proc_schedule();

  /* Woken up, child should be zombie now */
  child = proc_get(pid);
  if(child && child->state == PROC_STATE_ZOMBIE) {
    i64 code = child->exit_code;
    proc_release_image(child);
    child->state     = PROC_STATE_FREE;
    vmm_destroy_user_mappings(child->cr3);
    kfree(child->kernel_stack);
    return code;
  }

  return -1;
}

/**
 * @brief Timer hook: request a reschedule at the next syscall boundary.
 *
 * Called from the PIT IRQ when preemptive scheduling is enabled.
 */
void proc_tick(void)
{
  need_resched = true;
}

const char *proc_name(const proc_t *p)
{
  return p ? p->name : "(none)";
}

void proc_block(proc_t *p)
{
  if(p && (p->state == PROC_STATE_READY || p->state == PROC_STATE_RUNNING))
    p->state = PROC_STATE_BLOCKED;
}

void proc_wake(proc_t *p)
{
  if(p && p->state == PROC_STATE_BLOCKED)
    p->state = PROC_STATE_READY;
}

/**
 * @brief If a timer tick requested preemption, run the process scheduler.
 *
 * Called from syscall_dispatch before returning to user mode.
 */
void proc_check_resched(void)
{
  if(need_resched) {
    need_resched = false;
    proc_schedule();
  }
}

/**
 * @brief Schedule the next ready process to run.
 *
 * Performs simple round-robin scheduling. Searches for the next
 * PROC_STATE_READY process starting from the current process. If no ready
 * process is found, halts the CPU.
 */
void proc_schedule(void)
{
  cpu_disable_interrupts();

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
     * let it keep running — no context switch needed. */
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

/**
 * @brief Low-level context switch function.
 *
 * Defined in context.asm. Saves the current stack pointer to *old_rsp,
 * loads new_rsp into RSP, and performs the context switch.
 *
 * @param old_rsp Pointer to save current RSP (can be NULL for initial switch).
 * @param new_rsp New stack pointer to load.
 */
extern void context_switch(u64 *old_rsp, u64 new_rsp);

/**
 * @brief Switch to a different process.
 *
 * Updates process states, switches address spaces (CR3), updates TSS kernel
 * stack, restores TLS (FS base), and performs the context switch.
 *
 * @param next Process to switch to.
 */
void proc_switch(proc_t *next)
{
  if(next == current_proc) {
    cpu_enable_interrupts();
    return;
  }

  proc_t *prev = current_proc;

  /* Save current FS base (TLS) before switching */
  if(prev) {
    prev->fs_base = cpu_get_fs_base();
  }

  /* Update states */
  if(prev && prev->state == PROC_STATE_RUNNING) {
    prev->state = PROC_STATE_READY;
  }
  next->state  = PROC_STATE_RUNNING;
  current_proc = next;

  /* Set kernel stack for this process */
  tss_set_rsp0((u64)next->kernel_stack_top);
  current_kernel_rsp = (u64)next->kernel_stack_top;

  /* Set CR3 for proc_enter_first_time (used for new processes) */
  current_proc_cr3 = next->cr3;

  /* Switch address space */
  vmm_switch(next->cr3);

  /* Restore FS base (TLS) for new process. Must run even when 0: otherwise
   * the previous task's %fs leaks across switches (fatal after execve). */
  cpu_set_fs_base(next->fs_base);
  /* Context switch */
  if(prev) {
    context_switch(&prev->saved_rsp, next->saved_rsp);
  } else {
    /* First switch, just load new context */
    extern void context_switch_first(u64 new_rsp);
    context_switch_first(next->saved_rsp);
  }

  cpu_enable_interrupts();
}

/**
 * @brief Start the first user process from kernel initialization.
 *
 * Creates a process from the given ELF data, switches to its address space,
 * and jumps to user mode. Never returns.
 *
 * @param elf_data Pointer to ELF file data in memory.
 * @param elf_size Size of the ELF file in bytes.
 * @param name Name for the process.
 */
void proc_start_first(
    const void *elf_data, u64 elf_size, const char *name, const char *exe_path
)
{
  u64 pid = proc_create_mem(name, elf_data, elf_size, NULL, NULL);
  if(pid == 0) {
    console_print("[PROC] Failed to create first process\n");
    return;
  }

  proc_t *p = proc_get(pid);
  if(!p) {
    return;
  }

  if(exe_path && exe_path[0]) {
    kstrncpy(p->exe_path, exe_path, PROC_EXE_PATH_MAX);
    p->exe_path[PROC_EXE_PATH_MAX - 1] = '\0';
  } else {
    p->exe_path[0] = '\0';
  }

  /* Switch to first process */
  p->state     = PROC_STATE_RUNNING;
  current_proc = p;

  /* Install /dev/tty as fds 0 (stdin), 1 (stdout), 2 (stderr) so the first
   * process — and all its fork children — have real VFS-backed stdio instead
   * of relying on the sys_io.c fd-fallback paths. */
  {
    i64 tty = vfs_open("/dev/tty", O_RDWR);
    if(tty >= 0) {
      if(tty != 0)
        vfs_dup2(tty, 0);
      vfs_dup2(0, 1);
      vfs_dup2(0, 2);
      if(tty > 2)
        vfs_close(tty);
    }
  }

  /* Set kernel stack for this process */
  tss_set_rsp0((u64)p->kernel_stack_top);
  current_kernel_rsp = (u64)p->kernel_stack_top;

  /* Switch to process's address space */
  vmm_switch(p->cr3);

  /* Jump to process (never returns) - matches context_switch pop order */
  __asm__ volatile("mov %0, %%rsp\n"
                   "pop %%r15\n"
                   "pop %%r14\n"
                   "pop %%r13\n"
                   "pop %%r12\n"
                   "pop %%rbx\n"
                   "pop %%rbp\n"
                   "ret\n"
                   :
                   : "r"(p->saved_rsp)
                   : "memory");
}

/**
 * @brief Fork / clone (no threads): duplicate the calling task.
 *
 * @param frame        Saved syscall frame the child resumes from (RIP/RFLAGS,
 *                     plus a copy of every general-purpose register so the
 *                     child returns to the same user-mode RIP with @c rax = 0).
 * @param child_stack  If non-zero, the child resumes with this user RSP
 *                     (musl @c __clone). If zero, child uses the parent's
 *                     user RSP from @p frame (plain @c fork).
 * @param clone_flags  Bitmask: @c ALCOR_CLONE_VFORK makes the parent block
 *                     in @c PROC_STATE_BLOCKED until the child execve's or
 *                     exits (matches musl @c posix_spawn's wire usage).
 *
 * @return Child PID to the parent (the child returns 0 via @c rax in its
 *         own syscall frame), or negative errno on failure.
 */
static i64 proc_fork_impl(
    const syscall_frame_t *frame, u64 child_stack_arg, u32 clone_flags
)
{
  u64     child_rsp = child_stack_arg ? child_stack_arg : frame->rsp;
  proc_t *parent    = current_proc;
  if(!parent)
    return -ESRCH;

  /* Allocate child process slot */
  proc_t *child = proc_alloc();
  if(!child) {
    console_print("[PROC] fork: no free process slot\n");
    return -EAGAIN;
  }

  /* Clone the address space */
  child->cr3 = vmm_clone_address_space(parent->cr3);
  if(!child->cr3) {
    console_print("[PROC] fork: failed to clone address space\n");
    child->state = PROC_STATE_FREE;
    return -ENOMEM;
  }

  /* Allocate kernel stack for child */
  child->kernel_stack = kmalloc(PROC_KERNEL_STACK);
  if(!child->kernel_stack) {
    console_print("[PROC] fork: failed to allocate kernel stack\n");
    vmm_destroy_user_mappings(child->cr3);
    child->state = PROC_STATE_FREE;
    return -ENOMEM;
  }
  child->kernel_stack_top =
      (void *)((u64)child->kernel_stack + PROC_KERNEL_STACK);
  child->elf_image = parent->elf_image;
  elf_image_retain(child->elf_image);

  /* Copy user stack info (same virtual addresses, but different physical pages
   * in cloned space) */
  child->user_stack     = parent->user_stack;
  child->user_stack_top = parent->user_stack_top;

  /* Initialize child process */
  child->pid        = next_pid++;
  child->parent_pid = parent->pid;
  kstrncpy(child->name, parent->name, PROC_NAME_MAX);
  child->state             = PROC_STATE_READY;
  child->exit_code         = 0;
  child->waiting_for_pid   = 0;
  child->vfork_waiting_for = 0;
  child->fs_base           = parent->fs_base;

  /* Copy per-process memory state */
  child->program_break = parent->program_break;
  child->heap_break    = parent->heap_break;
  child->mmap_base     = parent->mmap_base;

  /* Inherit parent's open file descriptors and per-fd cloexec bits. */
  vfs_proc_inherit_fds(
      child->fds, child->fd_cloexec, parent->fds, parent->fd_cloexec
  );

  kstrncpy(child->cwd, parent->cwd, VFS_PATH_MAX);
  kstrncpy(child->exe_path, parent->exe_path, PROC_EXE_PATH_MAX);
  child->exe_path[PROC_EXE_PATH_MAX - 1] = '\0';

  kmemcpy(&child->termios, &parent->termios, sizeof(child->termios));
  child->kbd_edit_len  = 0;
  child->kbd_ready_len = 0;

  /* POSIX fork: child inherits parent's signal dispositions and mask, but
   * starts with an empty pending set. Without this copy the child would
   * see whatever sig_actions table proc_alloc left behind (zeroed, i.e.
   * SIG_DFL across the board) instead of what the parent has registered. */
  kmemcpy(child->sig_actions, parent->sig_actions, sizeof child->sig_actions);
  child->sig_mask    = parent->sig_mask;
  child->sig_pending = 0;

  /* Copy user context from syscall frame */
  child->user_rip    = frame->rip;
  child->user_rsp    = child_rsp;
  child->user_rflags = frame->rflags;

  /* Build the child's kernel stack so that resuming it via context_switch
   * lands in proc_fork_child_entry, which pops the saved syscall frame and
   * SYSRETs back into the user code with rax = 0.
   *
   * Layout (top → bottom of stack):
   *   syscall_frame_t   ← child_frame (copy of parent's, with rax = 0)
   *   proc_fork_child_entry   ← context_switch's ret target
   *   r15 r14 r13 r12 rbx rbp ← popped by context_switch
   */
  u64 *ksp = (u64 *)((u64)child->kernel_stack_top - sizeof(syscall_frame_t));
  syscall_frame_t *child_frame = (syscall_frame_t *)ksp;

  child_frame->r15    = frame->r15;
  child_frame->r14    = frame->r14;
  child_frame->r13    = frame->r13;
  child_frame->r12    = frame->r12;
  child_frame->r11    = frame->r11;
  child_frame->r10    = frame->r10;
  child_frame->r9     = frame->r9;
  child_frame->r8     = frame->r8;
  child_frame->rbp    = frame->rbp;
  child_frame->rdi    = frame->rdi;
  child_frame->rsi    = frame->rsi;
  child_frame->rdx    = frame->rdx;
  child_frame->rcx    = frame->rcx;
  child_frame->rbx    = frame->rbx;
  child_frame->rax    = 0; /* fork() returns 0 in the child */
  child_frame->rip    = frame->rip;
  child_frame->rflags = frame->rflags;
  child_frame->rsp    = child_rsp;

  extern void proc_fork_child_entry(void);
  *(--ksp) = (u64)proc_fork_child_entry; /* ret target after context_switch */

  /* Six zeroed callee-saved slots (context_switch pops r15..rbp in order). */
  for(int i = 0; i < 6; i++)
    *(--ksp) = 0;

  child->saved_rsp = (u64)ksp;

  if(clone_flags & ALCOR_CLONE_VFORK) {
    parent->vfork_waiting_for = child->pid;
    parent->state             = PROC_STATE_BLOCKED;
    proc_schedule();
  }

  /* Parent returns child PID */
  return (i64)child->pid;
}

i64 proc_fork(const void *syscall_frame)
{
  return proc_fork_impl((const syscall_frame_t *)syscall_frame, 0, 0);
}

i64 proc_clone(const syscall_frame_t *frame, u64 child_stack, u32 clone_flags)
{
  return proc_fork_impl(frame, child_stack, clone_flags);
}

/**
 * @brief Entry point for forked child processes.
 *
 * Defined in proc.asm. This function pops the saved syscall frame from the
 * kernel stack and performs sysret to return to user mode with RAX=0.
 */
extern void proc_fork_child_entry(void);

/**
 * @brief Wait for child process(es) to change state.
 *
 * Implements waitpid syscall semantics. Can wait for a specific child (pid >
 * 0), any child (pid == -1), or return immediately if no child is ready
 * (WNOHANG).
 *
 * @param pid Process ID: -1 for any child, >0 for specific child.
 * @param status Pointer to store child's exit status (can be NULL).
 * @param options Wait options (e.g., WNOHANG for non-blocking).
 * @return Child PID on success, 0 if WNOHANG and no child ready, negative on
 * error.
 */
i64 proc_waitpid(i64 pid, i32 *status, i32 options)
{
  proc_t *parent = current_proc;
  if(!parent)
    return -1;

  /* Find a child process */
  proc_t *child = NULL;

  if(pid == -1) {
    /* Wait for any child */
    for(int i = 0; i < PROC_MAX; i++) {
      if(proc_table[i].parent_pid == parent->pid &&
         proc_table[i].state != PROC_STATE_FREE) {
        if(proc_table[i].state == PROC_STATE_ZOMBIE) {
          child = &proc_table[i];
          break;
        }
      }
    }

    /* No zombie child found */
    if(!child) {
      /* Check if we have any children at all */
      int has_children = 0;
      for(int i = 0; i < PROC_MAX; i++) {
        if(proc_table[i].parent_pid == parent->pid &&
           proc_table[i].state != PROC_STATE_FREE) {
          has_children = 1;
          break;
        }
      }

      if(!has_children) {
        return -ECHILD;
      }

      if(options & WNOHANG) {
        return 0; /* No child ready yet */
      }

      /* Block until a child exits, looping against spurious wakeups. */
      while(!child) {
        parent->state           = PROC_STATE_BLOCKED;
        parent->waiting_for_pid = 0;
        proc_schedule();

        for(int i = 0; i < PROC_MAX; i++) {
          if(proc_table[i].parent_pid == parent->pid &&
             proc_table[i].state == PROC_STATE_ZOMBIE) {
            child = &proc_table[i];
            break;
          }
        }
      }
    }
  } else if(pid > 0) {
    /* Wait for specific child */
    child = proc_get(pid);
    if(!child || child->parent_pid != parent->pid) {
      return -ECHILD;
    }

    if(child->state != PROC_STATE_ZOMBIE) {
      if(options & WNOHANG) {
        return 0;
      }

      /* Loop in case we are woken by a signal before the child zombifies. */
      while(child->state != PROC_STATE_ZOMBIE) {
        parent->state           = PROC_STATE_BLOCKED;
        parent->waiting_for_pid = (u64)pid;
        proc_schedule();
        child = proc_get((u64)pid);
        if(!child || child->parent_pid != parent->pid)
          return -ECHILD;
      }
    }
  } else {
    /* pid == 0 or pid < -1: wait for process group (not implemented) */
    return -EINVAL;
  }

  if(!child || child->state != PROC_STATE_ZOMBIE) {
    return -ECHILD;
  }

  /* Get exit status */
  i64 child_pid = (i64)child->pid;
  if(status) {
    /* POSIX wait status: exit_code << 8 for normal termination */
    *status = (i32)((child->exit_code & 0xFF) << 8);
  }

  /* Free child */
  proc_release_image(child);
  child->state     = PROC_STATE_FREE;
  kfree(child->kernel_stack);
  vmm_destroy_user_mappings(child->cr3);

  return child_pid;
}
