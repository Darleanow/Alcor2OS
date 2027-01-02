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

enum
{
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

static bool save_avx;
static u8   g_default_fpu_state[sizeof(proc_table[0].fpu_state)]
    __attribute__((aligned(64)));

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

static void save_fpu(u8 *state)
{
  if(save_avx)
    __asm__ volatile("xsave64 (%0)" ::"r"(state), "a"(7), "d"(0) : "memory");
  else
    __asm__ volatile("fxsave64 (%0)" ::"r"(state) : "memory");
}

static void restore_fpu(const u8 *state)
{
  if(save_avx)
    __asm__ volatile("xrstor64 (%0)" ::"r"(state), "a"(7), "d"(0) : "memory");
  else
    __asm__ volatile("fxrstor64 (%0)" ::"r"(state) : "memory");
}

void proc_capture_default_fpu(bool avx)
{
  save_avx = avx;
  save_fpu(g_default_fpu_state);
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
 * The slot is zeroed, so nothing of its previous owner survives.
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
    p->thread_count = 1;
    kmemcpy(p->fpu_state, g_default_fpu_state, sizeof p->fpu_state);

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

  u64 string_count  = (argv && argv[0] ? argc : 1) + envc;
  u64 auxv_entries  = AUXV_BASE_ENTRIES + (has_phdr ? AUXV_PHDR_ENTRIES : 0);
  u64 padding_bytes = string_count * (sizeof(u64) - 1) + 15;
  u64 pointer_count = (u64)argc + envc + 3;
  u64 auxv_bytes    = auxv_entries * 2 * sizeof(u64);
  u64 overhead      = padding_bytes + pointer_count * sizeof(u64) + auxv_bytes;
  if(overhead > PROC_USER_STACK || string_bytes > PROC_USER_STACK - overhead)
    return false;

  u64 pages = (string_bytes + overhead + PAGE_SIZE - 1) / PAGE_SIZE;
  /* Leave one page for early stack growth. */
  if(pages < 2)
    pages = 2;
  else if(pages < PROC_USER_STACK / PAGE_SIZE)
    pages++;

  *argc_out  = argc;
  *envc_out  = envc;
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
 * populate p->user_*, p->program_break, p->mmap_base.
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
  u64 stack_top     = USER_STACK_TOP;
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
  p->elf_image    = elf_image;
  i64 setup_error = -E2BIG;

  int argc;
  int envc;
  u64 stack_pages;
  if(!proc_initial_stack_pages(
         name, argv, envp, elf_info.phdr != 0, &argc, &envc, &stack_pages
     ))
    goto setup_failed;

  if(!vmm_map_range_alloc(
         stack_top - stack_pages * PAGE_SIZE, stack_pages, VMM_WRITE | VMM_USER
     )) {
    setup_error = -ENOMEM;
    goto setup_failed;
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

  u64 env_ptrs[PROC_MAX_ARGV] = {0};
  for(int i = 0; i < envc; i++) {
    sp          = push_string(sp, envp[i]);
    env_ptrs[i] = sp;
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
  p->mmap_base        = USER_MMAP_BASE;

  p->user_rip    = elf_info.entry;
  p->user_rsp    = sp;
  p->user_rflags = 0x202; /* IF enabled */

  return 0;

setup_failed:
  proc_release_image(p);
  vmm_switch(old_cr3);
  return (int)setup_error;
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

/* A vfork child must never clear or reap the caller's page tables. */
static void detach_vfork_mm(proc_t *p)
{
  if(p->vfork_private_cr3) {
    p->cr3               = p->vfork_private_cr3;
    p->vfork_private_cr3 = 0;
    vmm_switch(p->cr3);
  }
}

i64 proc_exec_replace_image(
    proc_t *p, const char *name, i64 elf_fd, char *const argv[],
    char *const envp[]
)
{
  /* We are running on @p p (this is its syscall handler), so p->cr3 IS the
   * current cr3. Wipe the user-space portion before loading the new image. */
  if(p->vfork_private_cr3)
    detach_vfork_mm(p);
  else
    vmm_clear_user_mappings(p->cr3);
  p->clear_child_tid = 0;
  proc_release_image(p);

  int rc = proc_setup_image(p, name, NULL, 0, elf_fd, argv, envp);
  if(rc < 0)
    return rc;

  /* Old TLS base pointed into the previous address space. Mappings are gone,
   * but %fs MSR is not cleared by loading a new ELF - keep proc_t in sync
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
   * memory - first signal delivery faults and the new image dies. */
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
  proc_wakeup(&parent->vfork_waiting_for);
}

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
 * @param code Exit code, or the opposite of the signal that ends the process.
 */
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

  /* Reparent children to init (PID 1) */
  for(int i = 0; i < PROC_MAX; i++) {
    if(proc_table[i].state != PROC_STATE_FREE &&
       proc_table[i].parent_pid == p->pid) {
      proc_table[i].parent_pid = 1;
    }
  }

  /* Notify the parent, which can be in waitpid. */
  const proc_t *parent = proc_get(p->parent_pid);
  if(parent) {
    proc_signal(p->parent_pid, SIGCHLD);
    proc_wakeup(parent);
  }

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

/* Address space, kernel stack, TLS and FPU state, then the registers. */
void proc_switch(proc_t *next)
{
  if(next == current_proc) {
    next->state = PROC_STATE_RUNNING;
    cpu_enable_interrupts();
    return;
  }

  proc_t *prev = current_proc;

  /* Save current FS base (TLS) before switching */
  if(prev) {
    prev->fs_base = cpu_get_fs_base();
    save_fpu(prev->fpu_state);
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

  /* Switch address space */
  if(!prev || prev->cr3 != next->cr3)
    vmm_switch(next->cr3);
  restore_fpu(next->fpu_state);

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
   * process - and all its fork children - have real VFS-backed stdio instead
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

  child->user_stack     = parent->user_stack;
  child->user_stack_top = parent->user_stack_top;

  child->pid        = next_pid++;
  child->parent_pid = thread ? 0 : parent->pid;
  save_fpu(child->fpu_state);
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

i64 proc_waitpid(i64 pid, i32 *status, i32 options)
{
  const proc_t *parent = current_proc;
  if(!parent)
    return -1;

  if(pid == 0 || pid < -1)
    return -EINVAL;

  for(;;) {
    bool found = false;
    for(int i = 0; i < PROC_MAX; i++) {
      proc_t *child = &proc_table[i];
      if(child->state == PROC_STATE_FREE || child->parent_pid != parent->pid)
        continue;
      if(pid != -1 && child->pid != (u64)pid)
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
