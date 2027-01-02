#include "test_common.h"
#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/ktermios.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/elf.h>
#include <alcor2/proc/proc.h>
#include <alcor2/types.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

void *kmalloc(u64 size)
{
  return malloc(size);
}
void kfree(void *ptr)
{
  free(ptr);
}
void *kzalloc(u64 size)
{
  void *p = malloc(size);
  if(p)
    memset(p, 0, size);
  return p;
}

static u64 woken_address;
void       sys_futex_wake_address(u64 addr, u32 count)
{
  (void)count;
  woken_address = addr;
}
void sys_futex_cancel_waiter(u64 tid)
{
  (void)tid;
}
bool user_range_writable(u64 addr, u64 size)
{
  (void)size;
  return addr != 0;
}
bool vmm_is_user_ptr(const void *ptr)
{
  return (u64)ptr < 0x800000000000ULL;
}

static bool g_vmm_create_fail = false;
static u64  g_mapped_virt;
static u8  *g_mapped_page;
static i64  g_file_cache_result = -EIO;
static u64  g_cached_page_phys;
u64         vmm_create_address_space(void)
{
  return g_vmm_create_fail ? 0 : 0x1000;
}
void vmm_destroy_user_mappings(u64 cr3)
{
  (void)cr3;
}
static u64 g_cleared;
void       vmm_clear_user_mappings(u64 cr3)
{
  g_cleared = cr3;
}
void vmm_switch(u64 cr3)
{
  (void)cr3;
}
u64 vmm_get_current_pml4(void)
{
  return 0x1000;
}
u64 vmm_get_hhdm(void)
{
  return 0;
}
static bool g_vmm_resolves; /* lazy page or copy on write */
bool        vmm_handle_fault(u64 virt, bool write)
{
  (void)virt;
  return g_vmm_resolves && write;
}
static u64 g_present;
u64        vmm_get_phys(u64 virt)
{
  return virt == g_present ? 0x5000 : 0;
}
static int g_shares;
void       pmm_share(void *page)
{
  (void)page;
  g_shares++;
}
static u64 g_mapped_flags;
bool       vmm_map_in(u64 cr3, u64 virt, u64 phys, u64 flags)
{
  (void)cr3;
  g_mapped_flags = flags;
  g_mapped_virt = virt;
  g_mapped_page = (u8 *)phys;
  return true;
}
void *pmm_alloc(void)
{
  return malloc(PAGE_SIZE);
}
void pmm_free(void *page)
{
  free(page);
}
i64 file_cache_get_page(
    const vfs_file_ref_t *file, u64 mount_id, u64 ino, u64 file_offset,
    u64 file_size, u64 *phys
)
{
  (void)file;
  (void)mount_id;
  (void)ino;
  (void)file_offset;
  (void)file_size;
  if(g_file_cache_result == 0)
    *phys = g_cached_page_phys;
  return g_file_cache_result;
}
i64 vfs_file_ref_read_at(
    const vfs_file_ref_t *file, void *buf, u64 count, u64 offset
)
{
  (void)file;
  (void)buf;
  (void)count;
  (void)offset;
  return -EIO;
}
static bool g_vmm_clone_fail = false;
u64         vmm_clone_address_space(u64 cr3)
{
  (void)cr3;
  return g_vmm_clone_fail ? 0 : 0x2000;
}

static u64 g_stack_pages;
bool       vmm_map_range_alloc(u64 virt, u64 count, u64 flags)
{
  (void)virt;
  (void)flags;
  g_stack_pages = count;
  return true;
}

static i64 g_elf_load_ret;
i64        elf_load(i64 fd, elf_info_t *info, elf_image_t **image_out)
{
  (void)fd;
  *info = (elf_info_t) {
      .entry = 0x400010, .end = 0x402345, .phdr = 0x400040, .phnum = 3
  };
  *image_out = NULL;
  return g_elf_load_ret;
}
static u64 g_free_memory;
u64        pmm_get_free(void)
{
  return g_free_memory;
}
void elf_image_retain(elf_image_t *image)
{
  (void)image;
}
void elf_image_release(elf_image_t *image)
{
  (void)image;
}

void vfs_proc_init_fds(i32 *fds)
{
  (void)fds;
}
void vfs_proc_release_fds(i32 *fds)
{
  (void)fds;
}
void vfs_proc_close_cloexec_fds(void) {}
void vfs_proc_inherit_fds(
    i32 *child_fds, u8 *child_clox, const i32 *parent_fds, const u8 *parent_clox
)
{
  (void)child_fds;
  (void)child_clox;
  (void)parent_fds;
  (void)parent_clox;
}

static const char *g_opened;
i64                vfs_open(const char *path, u32 flags)
{
  g_opened = path;
  (void)flags;
  return 0;
}
i64 vfs_dup2(i64 oldfd, i64 newfd)
{
  (void)oldfd;
  return newfd;
}
i64 vfs_close(i64 fd)
{
  (void)fd;
  return 0;
}

static u64 g_signalled[PROC_MAX];
static int g_signal_count = 0;
static int g_last_signal;
static u64 g_last_signal_pid;
void       proc_signal(u64 pid, int signum)
{
  g_last_signal                 = signum;
  g_last_signal_pid             = pid;
  g_signalled[g_signal_count++] = pid;
}
bool proc_has_signal(proc_t *p)
{
  (void)p;
  return false;
}
int proc_fatal_signal(proc_t *p)
{
  (void)p;
  return 0;
}
static u64 g_now = 0;
u64        pit_get_ns(void)
{
  return g_now;
}

jmp_buf halt_jmp;
void    cpu_halt(void)
{
  longjmp(halt_jmp, 1);
}
void        cpu_disable_interrupts(void) {}
void        cpu_enable_interrupts(void) {}

void        proc_fork_child_entry(void) {}
static void (*g_context_switch_cb)(void) = NULL;
void        context_switch(u64 *old_rsp, u64 new_rsp)
{
  (void)old_rsp;
  (void)new_rsp;
  if(g_context_switch_cb) {
    g_context_switch_cb();
    g_context_switch_cb = NULL; /* one-shot */
  }
}
void context_switch_first(u64 new_rsp)
{
  (void)new_rsp;
}

void tss_set_rsp0(u64 rsp0)
{
  (void)rsp0;
}
u64 cpu_get_fs_base(void)
{
  return 0;
}
void cpu_set_fs_base(u64 base)
{
  (void)base;
}

static bool g_releases, g_relative;
static bool g_own_screen;
static u32  g_tick_rate;
static int  g_mode_changes;
void        kbd_set_release_events(bool b)
{
  g_releases = b;
  g_mode_changes++;
}
void mouse_set_relative(bool b)
{
  g_relative = b;
  g_mode_changes++;
}
void fb_console_yield(void)
{
  g_own_screen = true;
  g_mode_changes++;
}
void fb_console_reclaim(void)
{
  g_own_screen = false;
  g_mode_changes++;
}
void pit_set_frequency(u32 frequency)
{
  g_tick_rate = frequency;
  g_mode_changes++;
}

void console_print(const char *msg)
{
  (void)msg;
}
void console_printf(const char *fmt, ...)
{
  (void)fmt;
}

#include <alcor2/mm/memory_layout.h>
#include <sys/mman.h>

#include "../../src/kernel/process/exec.c"
#include "../../src/kernel/process/group.c"
#include "../../src/kernel/process/proc.c"
#include "../../src/kernel/process/sched.c"

static int setup(void **state)
{
  (void)state;
  mmap(
      (void *)USER_STACK_BASE, 8ULL * 1024 * 1024, PROT_READ | PROT_WRITE,
      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0
  );
  fpu_init(false);
  proc_init();
  current_proc          = NULL;
  next_pid              = 1;
  need_resched          = false;
  g_context_switch_cb   = NULL;
  g_signal_count        = 0;
  g_vmm_clone_fail      = false;
  g_vmm_create_fail     = false;
  g_free_memory = 1024 * 1024;
  g_cleared = 0;
  g_opened = NULL;
  g_mapped_virt         = 0;
  g_mapped_page         = NULL;
  g_file_cache_result   = -EIO;
  g_cached_page_phys    = 0;
  g_elf_load_ret        = 0;
  return 0;
}

static u64 new_process(const char *name)
{
  proc_t *p           = proc_alloc();
  p->cr3              = 0x1000;
  p->kernel_stack     = kmalloc(PROC_KERNEL_STACK);
  p->kernel_stack_top = (u8 *)p->kernel_stack + PROC_KERNEL_STACK;
  p->pid              = next_pid++;
  p->pgid             = p->pid;
  p->sid              = 1;
  p->state            = PROC_STATE_READY;
  kstrncpy(p->name, name, PROC_NAME_MAX);
  return p->pid;
}

static int teardown(void **state)
{
  (void)state;
  for(int i = 0; i < PROC_MAX; i++) {
    if(proc_table[i].state != PROC_STATE_FREE && proc_table[i].kernel_stack) {
      kfree(proc_table[i].kernel_stack);
      proc_table[i].kernel_stack = NULL;
    }
  }
  return 0;
}

static void test_pid_exhaustion(void **state)
{
  (void)state;
  syscall_frame_t frame  = {0};
  new_process("init");
  current_proc = &proc_table[0];

  int success_count = 0;
  i64 ret           = 0;
  for(int i = 0; i < PROC_MAX; i++) {
    ret = proc_fork(&frame);
    if(ret > 0)
      success_count++;
  }
  assert_int_equal(success_count, PROC_MAX - 1);
  ret = proc_fork(&frame);
  assert_int_equal(ret, -EAGAIN);
}

static void test_preemption_stress(void **state)
{
  (void)state;
  new_process("p1");
  new_process("p2");
  new_process("p3");
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[0]);
  proc_tick();
  proc_check_resched();
  assert_ptr_equal(current_proc, &proc_table[1]);
  proc_tick();
  proc_check_resched();
  assert_ptr_equal(current_proc, &proc_table[2]);
  proc_tick();
  proc_check_resched();
  assert_ptr_equal(current_proc, &proc_table[0]);
}

static void thread_body(void) {}

static void test_kernel_thread_starts_in_its_body(void **state)
{
  (void)state;
  assert_true(proc_kernel_thread("worker", thread_body));
  const proc_t *p = NULL;
  for(int i = 0; i < PROC_MAX; i++)
    if(strcmp(proc_table[i].name, "worker") == 0)
      p = &proc_table[i];
  assert_non_null(p);
  assert_int_equal(p->state, PROC_STATE_READY);
  assert_int_equal(p->saved_rsp % 16, 0);
  assert_ptr_equal(((u64 *)p->saved_rsp)[6], thread_body);
}

static void test_wakeup_only_its_channel(void **state)
{
  (void)state;
  char *argv[] = {NULL};
  new_process("p1");
  new_process("p2");
  new_process("p3");
  proc_t *p = proc_table;
  for(int i = 0; i < 3; i++) {
    p[i].state        = PROC_STATE_BLOCKED;
    p[i].wait_channel = i < 2 ? argv : NULL;
  }
  proc_wakeup(argv);
  assert_int_equal(p[0].state, PROC_STATE_READY);
  assert_int_equal(p[1].state, PROC_STATE_READY);
  assert_int_equal(p[2].state, PROC_STATE_BLOCKED);
  p[0].state        = PROC_STATE_ZOMBIE;
  p[0].wait_channel = argv;
  proc_wakeup(argv);
  assert_int_equal(p[0].state, PROC_STATE_ZOMBIE);
}

static void test_tick_ends_timed_waits(void **state)
{
  (void)state;
  new_process("p1");
  proc_t *p = proc_table;
  p->state  = PROC_STATE_BLOCKED;
  proc_tick();
  assert_int_equal(p->state, PROC_STATE_BLOCKED);
  g_now      = 99;
  p->wake_at = 100;
  proc_tick();
  assert_int_equal(p->state, PROC_STATE_BLOCKED);
  g_now = 100;
  proc_tick();
  assert_int_equal(p->state, PROC_STATE_READY);
  g_now = 0;
}

static void test_waitpid_edge_cases(void **state)
{
  (void)state;
  new_process("parent");
  current_proc        = &proc_table[0];
  current_proc->state = PROC_STATE_RUNNING;

  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  assert_true(child_pid > 0);
  proc_t *child = proc_get(child_pid);
  assert_non_null(child);

  i32 status = 0;
  i64 ret    = proc_waitpid(child_pid, &status, WNOHANG);
  assert_int_equal(ret, 0);

  child->state     = PROC_STATE_ZOMBIE;
  child->exit_code = 42;
  ret              = proc_waitpid(child_pid, &status, 0);
  assert_int_equal(ret, child_pid);
  assert_int_equal(status, 42 << 8);
  assert_int_equal(child->state, PROC_STATE_FREE);

  ret = proc_waitpid(9999, &status, 0);
  assert_int_equal(ret, -ECHILD);
}

static void test_proc_init_clears_table(void **state)
{
  (void)state;
  proc_table[3].state = PROC_STATE_RUNNING;
  proc_table[3].pid   = 99;
  proc_init();
  for(int i = 0; i < PROC_MAX; i++) {
    assert_int_equal(proc_table[i].state, PROC_STATE_FREE);
    assert_int_equal(proc_table[i].pid, 0);
  }
}

static void test_proc_current_returns_current_proc(void **state)
{
  (void)state;
  new_process("p");
  current_proc = &proc_table[0];
  assert_ptr_equal(proc_current(), &proc_table[0]);
  current_proc = NULL;
  assert_null(proc_current());
}

static void test_proc_page_fault_loads_segment_page(void **state)
{
  (void)state;
  static u8 cached_page[PAGE_SIZE];
  memset(cached_page, 0, sizeof(cached_page));
  cached_page[5] = 'a';
  cached_page[6] = 'b';
  cached_page[7] = 'c';

  elf_image_t image   = {0};
  image.file          = (vfs_file_ref_t *)1;
  image.file_size     = PAGE_SIZE;
  image.segment_count = 1;
  image.segments[0]   = (elf_load_segment_t) {
        .vaddr       = 0x400003,
        .memsz       = PAGE_SIZE,
        .filesz      = 3,
        .file_offset = 5,
        .flags       = PF_W,
  };

  proc_t process      = {0};
  process.cr3         = 0x1000;
  process.elf_image   = &image;
  proc_t thread       = {.leader = &process, .cr3 = process.cr3};
  current_proc        = &thread;
  g_file_cache_result = 0;
  g_cached_page_phys  = (u64)cached_page;

  assert_true(proc_handle_page_fault(0x400010, 4));
  assert_int_equal(g_mapped_virt, 0x400000);
  assert_non_null(g_mapped_page);
  assert_int_equal(g_mapped_page[2], 0);
  assert_int_equal(g_mapped_page[3], 'a');
  assert_int_equal(g_mapped_page[4], 'b');
  assert_int_equal(g_mapped_page[5], 'c');
  assert_int_equal(g_mapped_page[6], 0);
  assert_int_equal(g_mapped_page[PAGE_SIZE - 1], 0);
  assert_int_equal(g_mapped_flags, VMM_USER | VMM_WRITE);
  assert_false(proc_handle_page_fault(0x400010, 1));
  assert_false(proc_handle_page_fault(0x500000, 4));
  free(g_mapped_page);

  /* A thread loaded the page while this one was reading it */
  g_mapped_page = NULL;
  g_present     = 0x400000;
  assert_true(proc_handle_page_fault(0x400010, 4));
  assert_null(g_mapped_page);
  g_present = 0;

  /* A whole page of the file is not copied */
  image.segments[0] = (elf_load_segment_t) {
      .vaddr  = 0x400000,
      .memsz  = PAGE_SIZE,
      .filesz = PAGE_SIZE,
      .flags  = 0,
  };
  assert_true(proc_handle_page_fault(0x400010, 4));
  assert_ptr_equal(g_mapped_page, cached_page);
  assert_int_equal(g_mapped_flags, VMM_USER);
  image.segments[0].flags |= PF_W;
  assert_true(proc_handle_page_fault(0x400010, 4));
  assert_int_equal(g_mapped_flags, VMM_USER | VMM_COW);
  assert_int_equal(g_shares, 2);

  /* A write to a shared page */
  g_vmm_resolves = true;
  assert_true(proc_handle_page_fault(0x400010, 7));
  assert_false(proc_handle_page_fault(0x400010, 5));
  g_vmm_resolves = false;

  g_mapped_page = NULL;
  current_proc  = NULL;
}

static void test_proc_page_fault_allocates_stack_page(void **state)
{
  (void)state;
  proc_t process = {0};
  process.cr3    = 0x1000;
  current_proc   = &process;

  assert_true(proc_handle_page_fault(USER_STACK_TOP - 1, 2));
  assert_int_equal(g_mapped_virt, USER_STACK_TOP - PAGE_SIZE);
  assert_non_null(g_mapped_page);
  assert_int_equal(g_mapped_page[0], 0);
  assert_int_equal(g_mapped_page[PAGE_SIZE - 1], 0);
  assert_false(proc_handle_page_fault(USER_STACK_BASE - 1, 2));

  free(g_mapped_page);
  g_mapped_page = NULL;
  current_proc  = NULL;
}

static void test_proc_alloc_sets_cwd_to_root(void **state)
{
  (void)state;
  new_process("p");
  assert_string_equal(proc_table[0].cwd, "/");
}

static void test_proc_alloc_reuses_freed_slot(void **state)
{
  (void)state;
  u64     pid1   = new_process("p1");
  proc_t *p      = proc_get(pid1);
  p->state       = PROC_STATE_FREE;
  u64 pid2       = new_process("p2");
  assert_ptr_equal(proc_get(pid2), &proc_table[0]);
}

static void test_schedule_wraps_around_table(void **state)
{
  (void)state;
  new_process("p0");
  new_process("p1");
  proc_table[0].state = PROC_STATE_READY;
  proc_table[1].state = PROC_STATE_RUNNING;
  current_proc        = &proc_table[1];
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[0]);
}

static void test_schedule_running_yields_to_self(void **state)
{
  (void)state;
  new_process("p");
  proc_table[0].state = PROC_STATE_RUNNING;
  current_proc        = &proc_table[0];
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[0]);
}

static void test_schedule_skips_non_ready(void **state)
{
  (void)state;
  new_process("p0");
  new_process("p1");
  new_process("p2");
  proc_table[0].state = PROC_STATE_BLOCKED;
  proc_table[1].state = PROC_STATE_ZOMBIE;
  proc_table[2].state = PROC_STATE_READY;
  current_proc        = NULL;
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[2]);
}

static void test_schedule_prefers_next_in_ring(void **state)
{
  (void)state;
  new_process("p0");
  new_process("p1");
  new_process("p2");
  proc_table[0].state = PROC_STATE_READY;
  proc_table[1].state = PROC_STATE_READY;
  proc_table[2].state = PROC_STATE_READY;
  current_proc        = &proc_table[0];
  current_proc->state = PROC_STATE_READY;
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[1]);
}

static void test_proc_switch_noop_when_same(void **state)
{
  (void)state;
  new_process("p");
  proc_table[0].state = PROC_STATE_RUNNING;
  current_proc        = &proc_table[0];
  proc_switch(&proc_table[0]);
  assert_ptr_equal(current_proc, &proc_table[0]);
}

static void test_waitpid_any_child_finds_zombie(void **state)
{
  (void)state;
  new_process("parent");
  current_proc              = &proc_table[0];
  current_proc->state       = PROC_STATE_RUNNING;
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *child     = proc_get(child_pid);
  child->state              = PROC_STATE_ZOMBIE;
  child->exit_code          = 3;
  i32 status                = 0;
  i64 ret                   = proc_waitpid(-1, &status, 0);
  assert_int_equal(ret, child_pid);
  assert_int_equal(status, 3 << 8);
}

static void test_waitpid_any_child_wnohang_no_zombie(void **state)
{
  (void)state;
  new_process("parent");
  current_proc          = &proc_table[0];
  current_proc->state   = PROC_STATE_RUNNING;
  syscall_frame_t frame = {0};
  proc_fork(&frame);
  i32 status = 0;
  assert_int_equal(proc_waitpid(-1, &status, WNOHANG), 0);
}

static void test_waitpid_no_children_returns_echild(void **state)
{
  (void)state;
  new_process("lonely");
  current_proc        = &proc_table[0];
  current_proc->state = PROC_STATE_RUNNING;
  i32 status          = 0;
  assert_int_equal(proc_waitpid(-1, &status, WNOHANG), -ECHILD);
}

static void test_waitpid_non_child_returns_echild(void **state)
{
  (void)state;
  new_process("p1");
  u64 other           = new_process("p2");
  current_proc        = &proc_table[0];
  current_proc->state = PROC_STATE_RUNNING;
  i32 status          = 0;
  assert_int_equal(proc_waitpid((i64)other, &status, WNOHANG), -ECHILD);
}

static void test_proc_exit_wakes_waiting_parent(void **state)
{
  (void)state;
  new_process("init");
  u64 parent_pid            = new_process("parent");
  current_proc              = proc_get(parent_pid);
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *parent    = proc_get(parent_pid);
  proc_t         *child     = proc_get(child_pid);
  parent->state             = PROC_STATE_BLOCKED;
  parent->wait_channel      = parent;
  current_proc              = child;
  if(setjmp(halt_jmp) == 0)
    proc_exit(5);
  assert_int_equal(parent->state, PROC_STATE_READY);
  assert_int_equal(child->exit_code, 5);
  assert_int_equal(child->state, PROC_STATE_ZOMBIE);
}

static void test_proc_exit_does_not_wake_unrelated_parent(void **state)
{
  (void)state;
  char *argv[] = {NULL};
  new_process("init");
  u64 parent_pid            = new_process("parent");
  current_proc              = proc_get(parent_pid);
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *parent    = proc_get(parent_pid);
  parent->state             = PROC_STATE_BLOCKED;
  parent->wait_channel      = argv;
  current_proc              = proc_get(child_pid);
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_int_equal(parent->state, PROC_STATE_BLOCKED);
}

static void test_fork_child_inherits_cwd(void **state)
{
  (void)state;
  new_process("parent");
  current_proc        = &proc_table[0];
  current_proc->state = PROC_STATE_RUNNING;
  kstrncpy(current_proc->cwd, "/usr/bin", VFS_PATH_MAX);
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  assert_string_equal(proc_get(child_pid)->cwd, "/usr/bin");
}

static void test_fork_child_pid_is_monotonic(void **state)
{
  (void)state;
  new_process("parent");
  current_proc          = &proc_table[0];
  current_proc->state   = PROC_STATE_RUNNING;
  syscall_frame_t frame = {0};
  i64             pid1  = proc_fork(&frame);
  i64             pid2  = proc_fork(&frame);
  assert_true(pid2 > pid1);
}

static void test_fork_child_parent_pid_set(void **state)
{
  (void)state;
  new_process("parent");
  current_proc               = &proc_table[0];
  current_proc->state        = PROC_STATE_RUNNING;
  u64             parent_pid = current_proc->pid;
  syscall_frame_t frame      = {0};
  i64             child_pid  = proc_fork(&frame);
  assert_int_equal(proc_get(child_pid)->parent_pid, (int)parent_pid);
}

static void test_proc_get_null_on_missing(void **state)
{
  (void)state;
  assert_null(proc_get(9999));
  assert_null(proc_get(0));
}

static void test_proc_get_finds_existing(void **state)
{
  (void)state;
  u64     pid    = new_process("p");
  proc_t *p      = proc_get(pid);
  assert_non_null(p);
  assert_int_equal(p->pid, pid);
}

static void test_proc_get_ignores_free_slot(void **state)
{
  (void)state;
  proc_table[0].pid   = 42;
  proc_table[0].state = PROC_STATE_FREE;
  assert_null(proc_get(42));
}

static void test_proc_name(void **state)
{
  (void)state;
  assert_string_equal(proc_name(NULL), "(none)");
  new_process("hello");
  assert_string_equal(proc_name(&proc_table[0]), "hello");
}

static void test_proc_schedule_picks_first_ready(void **state)
{
  (void)state;
  new_process("p0");
  new_process("p1");
  proc_table[0].state = PROC_STATE_BLOCKED;
  proc_table[1].state = PROC_STATE_READY;
  proc_schedule();
  assert_ptr_equal(current_proc, &proc_table[1]);
}

static void test_proc_check_resched_clears_flag(void **state)
{
  (void)state;
  new_process("p");
  proc_table[0].state = PROC_STATE_READY;
  need_resched        = true;
  proc_check_resched();
  assert_false(need_resched);
}

static void test_proc_tick_sets_resched(void **state)
{
  (void)state;
  need_resched = false;
  proc_tick();
  assert_true(need_resched);
}

static void test_proc_signal_broadcast_skips_free(void **state)
{
  (void)state;
  new_process("p0");
  new_process("p1");
  proc_table[0].state = PROC_STATE_FREE;
  proc_table[1].state = PROC_STATE_FREE;
  proc_signal_broadcast(9);
  assert_int_equal(g_signal_count, 0);
}

static void test_waitpid_wnohang_no_zombie(void **state)
{
  (void)state;
  new_process("parent");
  current_proc               = &proc_table[0];
  current_proc->state        = PROC_STATE_RUNNING;
  syscall_frame_t frame      = {0};
  i64             child_pid  = proc_fork(&frame);
  proc_get(child_pid)->state = PROC_STATE_READY;
  i32 status                 = 0;
  assert_int_equal(proc_waitpid(child_pid, &status, WNOHANG), 0);
}

static void test_init_reaps_the_orphans(void **state)
{
  (void)state;
  new_process("init");
  proc_t *parent        = proc_get(new_process("parent"));
  current_proc          = parent;
  syscall_frame_t frame = {0};
  proc_t         *child = proc_get(proc_fork(&frame));
  child->state          = PROC_STATE_ZOMBIE;
  parent->parent_pid    = 99;

  proc_t *init       = &proc_table[0];
  init->state        = PROC_STATE_BLOCKED;
  init->wait_channel = init;
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_int_equal(child->parent_pid, INIT_PID);
  assert_ptr_equal(current_proc, init);
  assert_int_equal(proc_waitpid(-1, NULL, 0), child->pid);
}

static void test_system_stops_without_init(void **state)
{
  (void)state;
  new_process("init");
  new_process("other");
  current_proc = &proc_table[0];
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_ptr_equal(current_proc, &proc_table[0]);
}

static void test_proc_signal_broadcast_signals_running(void **state)
{
  (void)state;
  u64   p0              = new_process("p0");
  u64   p1              = new_process("p1");
  u64   dead            = new_process("dead");
  proc_get(dead)->state = PROC_STATE_FREE;
  proc_get(new_process("kernel"))->pgid = 0;
  proc_signal_broadcast(SIGUSR1);
  assert_int_equal(g_signal_count, 2);
  assert_int_equal(g_signalled[0], p0);
  assert_int_equal(g_signalled[1], p1);
}

/* proc_waitpid: fills status when child is zombie */
static void test_waitpid_fills_status(void **state)
{
  (void)state;
  new_process("parent");
  current_proc              = &proc_table[0];
  current_proc->state       = PROC_STATE_RUNNING;
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *child     = proc_get(child_pid);
  child->state              = PROC_STATE_ZOMBIE;
  child->exit_code          = 42;

  i32 status = 0;
  i64 ret    = proc_waitpid(child_pid, &status, 0);
  assert_int_equal(ret, child_pid);
  assert_int_equal(status, (42 & 0xFF) << 8);
}

/* proc_waitpid: WNOHANG with a running child and no status */
static void test_waitpid_specific_not_zombie_wnohang_null_status(void **state)
{
  (void)state;
  new_process("parent");
  current_proc               = &proc_table[0];
  current_proc->state        = PROC_STATE_RUNNING;
  syscall_frame_t frame      = {0};
  i64             child_pid  = proc_fork(&frame);
  proc_get(child_pid)->state = PROC_STATE_READY;
  i64 ret                    = proc_waitpid(child_pid, NULL, WNOHANG);
  assert_int_equal(ret, 0);
}

static void test_waitpid_zombie_null_status(void **state)
{
  (void)state;
  new_process("parent");
  current_proc          = &proc_table[0];
  current_proc->state   = PROC_STATE_RUNNING;
  syscall_frame_t frame = {0};
  i64             pid   = proc_fork(&frame);
  proc_get(pid)->state  = PROC_STATE_ZOMBIE;
  assert_int_equal(proc_waitpid(pid, NULL, 0), pid);
}

static void test_leader_exits_first(void **state)
{
  (void)state;
  new_process("init");
  current_proc           = &proc_table[0];
  syscall_frame_t frame  = {0};
  proc_t         *leader = proc_get(proc_fork(&frame));
  current_proc           = leader;
  leader->state          = PROC_STATE_RUNNING;
  proc_t *worker =
      proc_get(proc_clone(&frame, 0x8000, ALCOR_CLONE_THREAD, 0, 0, 0));
  assert_non_null(worker);
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_int_equal(leader->state, PROC_STATE_EXITED_THREAD);
  assert_ptr_equal(current_proc, worker);
  assert_int_equal(leader->thread_count, 1);
  if(setjmp(halt_jmp) == 0)
    proc_exit(7);
  assert_int_equal(leader->state, PROC_STATE_ZOMBIE);
  assert_int_equal(leader->exit_code, 7);
  assert_int_equal(worker->state, PROC_STATE_FREE);
  assert_ptr_equal(current_proc, &proc_table[0]);
  proc_schedule();
}

static void test_thread_join(void **state)
{
  (void)state;
  new_process("parent");
  proc_t *leader = current_proc = &proc_table[0];
  leader->state                 = PROC_STATE_RUNNING;
  syscall_frame_t frame         = {0};
  u32             tid = 0, lock = 1;
  g_vmm_clone_fail = true;
  i64 id           = proc_clone(
      &frame, 0x8000,
      ALCOR_CLONE_THREAD | ALCOR_CLONE_SETTLS | ALCOR_CLONE_PARENT_SETTID |
          ALCOR_CLONE_CHILD_CLEARTID,
      (u64)&tid, (u64)&lock, 0x9000
  );
  assert_true(id > 0);
  proc_t *worker = proc_get(id);
  assert_int_equal(tid, id);
  assert_int_equal(worker->cr3, leader->cr3);
  assert_int_equal(worker->fs_base, 0x9000);
  assert_ptr_equal(proc_leader(worker), leader);
  assert_int_equal(leader->thread_count, 2);
  assert_int_equal(proc_waitpid(-1, NULL, WNOHANG), -ECHILD);
  leader->state = PROC_STATE_READY;
  current_proc  = worker;
  worker->state = PROC_STATE_RUNNING;
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_int_equal(lock, 0);
  assert_int_equal(woken_address, (u64)&lock);
  assert_int_equal(leader->thread_count, 1);
  assert_null(proc_get(id));
  proc_schedule();
}

static void test_proc_clone_delegates(void **state)
{
  (void)state;
  new_process("parent");
  current_proc              = &proc_table[0];
  current_proc->state       = PROC_STATE_RUNNING;
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_clone(&frame, 0, 0, 0, 0, 0);
  assert_true(child_pid > 0);
}

/* proc_waitpid any-child blocking loop: child not zombie at first scan,
   becomes zombie inside context_switch callback */
static proc_t *g_blocking_child;
static void    make_child_zombie(void)
{
  if(g_blocking_child)
    g_blocking_child->state = PROC_STATE_ZOMBIE;
}

static void free_child(void)
{
  kfree(g_blocking_child->kernel_stack);
  g_blocking_child->kernel_stack = NULL;
  g_blocking_child->state        = PROC_STATE_FREE;
}

static void test_waitpid_any_child_enters_blocking_loop(void **state)
{
  (void)state;
  new_process("parent");
  current_proc              = &proc_table[0];
  current_proc->state       = PROC_STATE_RUNNING;
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *child     = proc_get(child_pid);

  /* Child is READY (not zombie) so initial scan finds a non-zombie child */
  child->state     = PROC_STATE_READY;
  child->exit_code = 11;
  g_blocking_child = child;
  /* context_switch callback makes child zombie so loop exits */
  g_context_switch_cb = make_child_zombie;

  i32 status = 0;
  i64 ret    = proc_waitpid(-1, &status, 0);
  assert_int_equal(ret, child_pid);
}

/* proc_waitpid specific-child blocking: loop runs, child becomes zombie */
static void test_waitpid_specific_blocking_loop(void **state)
{
  (void)state;
  new_process("parent");
  current_proc              = &proc_table[0];
  current_proc->state       = PROC_STATE_RUNNING;
  syscall_frame_t frame     = {0};
  i64             child_pid = proc_fork(&frame);
  proc_t         *child     = proc_get(child_pid);

  /* Child is READY - not zombie - so blocking while loop will be entered */
  child->state        = PROC_STATE_READY;
  child->exit_code    = 5;
  g_blocking_child    = child;
  g_context_switch_cb = make_child_zombie;

  i64 ret = proc_waitpid(child_pid, NULL, 0);
  assert_int_equal(ret, child_pid);
}

/* proc_waitpid: the child is reaped by someone else while we sleep */
static void test_waitpid_specific_child_disappears_after_schedule(void **state)
{
  (void)state;
  new_process("parent");
  current_proc          = &proc_table[0];
  current_proc->state   = PROC_STATE_RUNNING;
  syscall_frame_t frame = {0};
  i64             pid   = proc_fork(&frame);
  g_blocking_child      = proc_get(pid);
  g_context_switch_cb   = free_child;
  assert_int_equal(proc_waitpid(pid, NULL, 0), -ECHILD);
}

/* proc_clone: no current_proc -> -ESRCH */
static void test_proc_fork_no_current_esrch(void **state)
{
  (void)state;
  current_proc          = NULL;
  syscall_frame_t frame = {0};
  i64             ret   = proc_fork(&frame);
  assert_int_equal(ret, -ESRCH);
}

/* proc_clone: vmm_clone_address_space fails -> -ENOMEM */
static void test_proc_fork_clone_fail_enomem(void **state)
{
  (void)state;
  new_process("init");
  current_proc          = &proc_table[0];
  g_vmm_clone_fail      = true;
  syscall_frame_t frame = {0};
  i64             ret   = proc_fork(&frame);
  assert_int_equal(ret, -ENOMEM);
  g_vmm_clone_fail = false;
}

/* proc_waitpid: no current proc -> -1 */
static void test_proc_waitpid_no_current(void **state)
{
  (void)state;
  current_proc = NULL;
  i64 ret      = proc_waitpid(-1, NULL, WNOHANG);
  assert_int_equal(ret, -1);
}

/* proc_waitpid: specific pid not a child -> -ECHILD */
static void test_proc_waitpid_specific_no_child_echild(void **state)
{
  (void)state;
  new_process("init");
  current_proc = &proc_table[0];
  /* pid 99 doesn't exist */
  i64 ret = proc_waitpid(99, NULL, WNOHANG);
  assert_int_equal(ret, -ECHILD);
}

static void test_exec_builds_the_stack(void **state)
{
  (void)state;
  new_process("old");
  proc_t *p                       = &proc_table[0];
  current_proc                    = p;
  p->sig_actions[SIGUSR1].sa_handler = 0x1234;
  p->sig_actions[SIGUSR2].sa_handler = SIG_IGN;
  char *argv[]                    = {"prog", "arg", NULL};
  char *envp[]                    = {"HOME=/", NULL};
  assert_int_equal(proc_exec("/bin/prog", 3, argv, envp), 0);

  const u64 *sp = (const u64 *)p->user_rsp;
  assert_int_equal(p->user_rsp % 16, 0);
  assert_int_equal(sp[0], 2);
  assert_string_equal((const char *)sp[1], "prog");
  assert_string_equal((const char *)sp[2], "arg");
  assert_int_equal(sp[3], 0);
  assert_string_equal((const char *)sp[4], "HOME=/");
  assert_int_equal(sp[5], 0);
  assert_int_equal(sp[6], AT_PHDR);
  assert_int_equal(sp[7], 0x400040);

  assert_int_equal(g_cleared, 0x1000);
  assert_int_equal(g_stack_pages, 1);
  assert_int_equal(p->user_rip, 0x400010);
  assert_int_equal(p->program_break, 0x403000);
  assert_string_equal(p->name, "/bin/prog");
  assert_int_equal(p->sig_actions[SIGUSR1].sa_handler, SIG_DFL);
  assert_int_equal(p->sig_actions[SIGUSR2].sa_handler, SIG_IGN);
}

static void test_exec_error_keeps_the_program(void **state)
{
  (void)state;
  new_process("old");
  current_proc = &proc_table[0];
  char *none[] = {NULL};

  g_elf_load_ret = -ENOEXEC;
  assert_int_equal(proc_exec("/bin/text", 3, none, none), -ENOEXEC);
  g_elf_load_ret = 0;
  g_free_memory  = PAGE_SIZE;
  assert_int_equal(proc_exec("/bin/prog", 3, none, none), -ENOMEM);

  assert_int_equal(g_cleared, 0);
  assert_string_equal(current_proc->name, "old");
}

static void test_exec_wakes_the_vfork_parent(void **state)
{
  (void)state;
  new_process("parent");
  proc_t *parent            = &proc_table[0];
  current_proc              = parent;
  syscall_frame_t frame     = {0};
  proc_t         *child     = proc_get(proc_fork(&frame));
  parent->state             = PROC_STATE_BLOCKED;
  parent->vfork_waiting_for = child->pid;
  parent->wait_channel      = &parent->vfork_waiting_for;

  current_proc             = child;
  child->vfork_private_cr3 = 0x3000;
  char *none[]             = {NULL};
  assert_int_equal(proc_exec("/bin/prog", 3, none, none), 0);
  assert_int_equal(child->cr3, 0x3000);
  assert_int_equal(g_cleared, 0); /* still the memory of the parent */
  assert_int_equal(parent->state, PROC_STATE_READY);
  assert_int_equal(parent->vfork_waiting_for, 0);
}

static void test_start_first(void **state)
{
  (void)state;
  g_elf_load_ret = -ENOEXEC;
  assert_int_equal(proc_start_first("/init/bad"), -ENOEXEC);

  setup(NULL);
  assert_int_equal(proc_start_first("/init/shell"), 0);
  assert_string_equal(g_opened, "/init/shell");
  assert_int_equal(current_proc->pid, 1);
  assert_int_equal(current_proc->state, PROC_STATE_RUNNING);
  const syscall_frame_t *frame = current_proc->kernel_stack_top;
  assert_int_equal(frame[-1].rip, 0x400010);
  assert_int_equal(frame[-1].rsp, current_proc->user_rsp);
}

static void test_children_are_in_the_group(void **state)
{
  (void)state;
  current_proc          = proc_get(new_process("shell"));
  syscall_frame_t frame = {0};
  proc_t         *child = proc_get(proc_fork(&frame));
  assert_int_equal(child->pgid, current_proc->pgid);
  assert_int_equal(child->sid, current_proc->sid);
}

static void test_set_group(void **state)
{
  (void)state;
  proc_t *init          = proc_get(new_process("init"));
  current_proc          = proc_get(new_process("shell"));
  syscall_frame_t frame = {0};
  proc_t         *a     = proc_get(proc_fork(&frame));
  proc_t         *b     = proc_get(proc_fork(&frame));

  assert_int_equal(proc_set_group(b->pid, a->pid), -EPERM); /* not a group */
  assert_int_equal(proc_set_group(a->pid, 0), 0);
  assert_int_equal(a->pgid, a->pid);
  assert_int_equal(proc_set_group(b->pid, a->pid), 0);
  assert_int_equal(b->pgid, a->pid);
  assert_int_equal(proc_set_group(0, a->pid), 0);
  assert_int_equal(proc_set_group(0, 0), 0);
  assert_int_equal(current_proc->pgid, current_proc->pid);

  assert_int_equal(proc_set_group(init->pid, 0), -ESRCH); /* not a child */
  assert_int_equal(proc_set_group(99, 0), -ESRCH);
  current_proc = init;
  assert_int_equal(proc_set_group(0, 0), -EPERM); /* leads the session */
}

static void test_new_session(void **state)
{
  (void)state;
  current_proc = proc_get(new_process("shell"));
  assert_int_equal(proc_new_session(), -EPERM); /* leads a group */
  syscall_frame_t frame = {0};
  current_proc          = proc_get(proc_fork(&frame));
  assert_int_equal(proc_new_session(), current_proc->pid);
  assert_int_equal(current_proc->sid, current_proc->pid);
  assert_int_equal(proc_group_session(current_proc->pid), current_proc->pid);
  assert_int_equal(proc_group_session(99), 0);
}

static void test_signal_group(void **state)
{
  (void)state;
  u64 a             = new_process("a");
  u64 b             = new_process("b");
  proc_get(b)->pgid = a;
  new_process("c");
  assert_int_equal(proc_signal_group(a, SIGINT), 0);
  assert_int_equal(g_signal_count, 2);
  assert_int_equal(g_signalled[0], a);
  assert_int_equal(g_signalled[1], b);
  assert_int_equal(proc_signal_group(99, SIGINT), -ESRCH);
}

static void test_waitpid_of_a_group(void **state)
{
  (void)state;
  current_proc          = proc_get(new_process("shell"));
  syscall_frame_t frame = {0};
  proc_t         *same  = proc_get(proc_fork(&frame));
  proc_t         *other = proc_get(proc_fork(&frame));
  proc_set_group(other->pid, 0);
  i64 pgid     = (i64)other->pgid;
  other->state = PROC_STATE_ZOMBIE;
  assert_int_equal(proc_waitpid(0, NULL, WNOHANG), 0);
  assert_int_equal(proc_waitpid(-pgid, NULL, WNOHANG), pgid);
  assert_int_equal(proc_waitpid(-pgid, NULL, WNOHANG), -ECHILD);
  same->state = PROC_STATE_ZOMBIE;
  assert_int_equal(proc_waitpid(0, NULL, WNOHANG), same->pid);
}

static void test_modes_last_as_long_as_their_process(void **state)
{
  (void)state;
  current_proc = proc_get(new_process("init"));
  proc_t *game = proc_get(new_process("game"));
  proc_t *tool = proc_get(new_process("tool"));
  current_proc = game;
  proc_set_modes(MODE_ALL, true);
  assert_true(g_releases && g_relative && g_own_screen);
  assert_int_equal(g_tick_rate, PIT_TICK_HZ_FAST);

  /* Another process ends: nothing changes, the mouse keeps its events. */
  g_mode_changes = 0;
  current_proc   = tool;
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_int_equal(g_mode_changes, 0);

  current_proc        = game;
  proc_table[0].state = PROC_STATE_READY; /* to run next */
  proc_set_modes(MODE_MOUSE_RELATIVE, false);
  assert_false(g_relative);
  assert_true(g_releases);
  if(setjmp(halt_jmp) == 0)
    proc_exit(0);
  assert_false(g_releases || g_own_screen);
  assert_int_equal(g_tick_rate, PIT_TICK_HZ);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup_teardown(test_pid_exhaustion, setup, teardown),
      cmocka_unit_test_setup_teardown(test_preemption_stress, setup, teardown),
      cmocka_unit_test_setup_teardown(test_kernel_thread_starts_in_its_body, setup, teardown),
      cmocka_unit_test_setup_teardown(test_wakeup_only_its_channel, setup, teardown),
      cmocka_unit_test_setup_teardown(test_tick_ends_timed_waits, setup, teardown),
      cmocka_unit_test_setup_teardown(test_waitpid_edge_cases, setup, teardown),
      cmocka_unit_test_setup_teardown(
          test_proc_init_clears_table, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_current_returns_current_proc, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_page_fault_loads_segment_page, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_page_fault_allocates_stack_page, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_alloc_sets_cwd_to_root, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_alloc_reuses_freed_slot, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_schedule_wraps_around_table, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_schedule_running_yields_to_self, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_schedule_skips_non_ready, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_schedule_prefers_next_in_ring, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_switch_noop_when_same, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_any_child_finds_zombie, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_any_child_wnohang_no_zombie, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_no_children_returns_echild, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_non_child_returns_echild, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_exit_wakes_waiting_parent, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_exit_does_not_wake_unrelated_parent, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_fork_child_inherits_cwd, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_fork_child_pid_is_monotonic, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_fork_child_parent_pid_set, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_get_null_on_missing, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_get_finds_existing, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_get_ignores_free_slot, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(test_proc_name, setup, teardown),
      cmocka_unit_test_setup_teardown(
          test_proc_schedule_picks_first_ready, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_check_resched_clears_flag, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_tick_sets_resched, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_signal_broadcast_skips_free, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_wnohang_no_zombie, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(test_init_reaps_the_orphans, setup, teardown),
      cmocka_unit_test_setup_teardown(test_system_stops_without_init, setup, teardown),
      cmocka_unit_test_setup_teardown(
          test_proc_signal_broadcast_signals_running, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_fills_status, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_specific_not_zombie_wnohang_null_status, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_zombie_null_status, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(test_leader_exits_first, setup, teardown),
      cmocka_unit_test_setup_teardown(test_thread_join, setup, teardown),
      cmocka_unit_test_setup_teardown(
          test_proc_clone_delegates, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_any_child_enters_blocking_loop, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_specific_blocking_loop, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_waitpid_specific_child_disappears_after_schedule, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_fork_no_current_esrch, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_fork_clone_fail_enomem, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_waitpid_no_current, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_proc_waitpid_specific_no_child_echild, setup, teardown
      ),
      cmocka_unit_test_setup_teardown(test_exec_builds_the_stack, setup, teardown),
      cmocka_unit_test_setup_teardown(test_exec_error_keeps_the_program, setup, teardown),
      cmocka_unit_test_setup_teardown(test_exec_wakes_the_vfork_parent, setup, teardown),
      cmocka_unit_test_setup_teardown(test_start_first, setup, teardown),
      cmocka_unit_test_setup(test_children_are_in_the_group, setup),
      cmocka_unit_test_setup(test_set_group, setup),
      cmocka_unit_test_setup(test_new_session, setup),
      cmocka_unit_test_setup(test_signal_group, setup),
      cmocka_unit_test_setup(test_waitpid_of_a_group, setup),
      cmocka_unit_test_setup(test_modes_last_as_long_as_their_process, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
