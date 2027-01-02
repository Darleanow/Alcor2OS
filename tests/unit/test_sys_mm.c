#include "test_common.h"
#include <alcor2/drivers/console.h>
#include "user_mocks.h"

#include <alcor2/fs/vfs.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/types.h>

#include <string.h>

void *kmalloc(u64 n)
{
  (void)n;
  return NULL;
}
void kfree(void *p)
{
  (void)p;
}
void *kmemcpy(void *d, const void *s, u64 n)
{
  return memcpy(d, s, n);
}
void kzero(void *d, u64 n)
{
  memset(d, 0, n);
}
void console_print(const char *s)
{
  (void)s;
}
void console_printf(const char *fmt, ...)
{
  (void)fmt;
}

bool vmm_is_user_range(const void *p, u64 n)
{
  (void)p;
  (void)n;
  return true;
}

static bool g_map_ok = true;
static u64  g_mapped_flags;
static bool g_lazy;
bool        vmm_map_range_alloc(u64 v, u64 c, u64 f)
{
  (void)v;
  (void)c;
  g_mapped_flags = f;
  g_lazy         = false;
  return g_map_ok;
}
bool vmm_map_range_lazy(u64 v, u64 c, u64 f)
{
  (void)v;
  (void)c;
  g_mapped_flags = f;
  g_lazy         = true;
  return g_map_ok;
}

static u64 g_phys = 0;
u64        vmm_get_phys(u64 v)
{
  (void)v;
  return g_phys;
}
static u64 g_unmapped_start;
static u64 g_unmapped_pages;
void       vmm_unmap_range(u64 v, u64 c)
{
  g_unmapped_start = v;
  g_unmapped_pages = c;
}
static u64  g_protected_start;
static u64  g_protected_pages;
static bool g_protected_writable;
void        vmm_protect_range(u64 v, u64 c, bool writable)
{
  g_protected_start    = v;
  g_protected_pages    = c;
  g_protected_writable = writable;
}
u64 vmm_get_hhdm(void)
{
  return 0;
}
static proc_t g_proc;
static bool   g_no_proc = false;
struct proc  *proc_current(void)
{
  return g_no_proc ? NULL : &g_proc;
}
void proc_schedule(void) {}

static i64        g_file_flags;
static u8  g_file_type;
static i64        g_file_size;
static i64        g_file_error;
static int        g_file_reads;
i64               vfs_get_flags(i64 fd)
{
  return fd == 3 ? g_file_flags : -EBADF;
}
i64 vfs_fstat(i64 fd, vfs_stat_t *st)
{
  (void)fd;
  st->type = g_file_type;
  return 0;
}
i64 vfs_pread(i64 fd, void *buf, u64 count, i64 offset)
{
  (void)fd;
  g_file_reads++;
  if(g_file_error)
    return g_file_error;
  if(offset >= g_file_size)
    return 0;
  i64 left = g_file_size - offset;
  i64 n    = left < (i64)count ? left : (i64)count;
  memset(buf, 'f', (size_t)n);
  return n;
}

#include "../../src/kernel/sys/sys_mm.c"

static int setup(void **state)
{
  (void)state;
  memset(&g_proc, 0, sizeof(g_proc));
  g_proc.mmap_base     = 0x100000;
  g_proc.program_break = 0x200000;
  g_map_ok             = true;
  g_phys               = 0;
  g_no_proc            = false;
  g_unmapped_pages     = 0;
  g_file_flags         = O_RDONLY;
  g_file_type          = VFS_FILE;
  g_file_size          = 0;
  g_file_error         = 0;
  g_file_reads         = 0;
  return 0;
}

static void align_down_already_aligned(void **state)
{
  (void)state;
  assert_int_equal(page_align_down(0x1000), 0x1000);
  assert_int_equal(page_align_down(0x2000), 0x2000);
}

static void align_down_truncates(void **state)
{
  (void)state;
  assert_int_equal(page_align_down(0x1001), 0x1000);
  assert_int_equal(page_align_down(0x1FFF), 0x1000);
  assert_int_equal(page_align_down(0x2001), 0x2000);
}

static void align_down_zero(void **state)
{
  (void)state;
  assert_int_equal(page_align_down(0), 0);
}

static void align_up_already_aligned(void **state)
{
  (void)state;
  assert_int_equal(page_align_up(0x1000), 0x1000);
  assert_int_equal(page_align_up(0x2000), 0x2000);
}

static void align_up_rounds_up(void **state)
{
  (void)state;
  assert_int_equal(page_align_up(1), 0x1000);
  assert_int_equal(page_align_up(0x1001), 0x2000);
  assert_int_equal(page_align_up(0x1FFF), 0x2000);
}

static void align_up_zero(void **state)
{
  (void)state;
  assert_int_equal(page_align_up(0), 0);
}

static void build_flags_read_only(void **state)
{
  (void)state;
  u64 f = build_vmm_flags(PROT_READ);
  assert_true(f & VMM_USER);
  assert_false(f & VMM_WRITE);
}

static void build_flags_read_write(void **state)
{
  (void)state;
  u64 f = build_vmm_flags(PROT_READ | PROT_WRITE);
  assert_true(f & VMM_WRITE);
}

static void build_flags_no_prot(void **state)
{
  (void)state;
  u64 f = build_vmm_flags(0);
  assert_false(f & VMM_WRITE);
}

static void mmap_zero_length_einval(void **state)
{
  (void)state;
  u64 ret = sys_mmap(0, 0, PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void mmap_fixed_addr_zero_einval(void **state)
{
  (void)state;
  /* MAP_FIXED with addr=0 is rejected */
  u64 ret =
      sys_mmap(0, 0x1000, PROT_READ, MAP_FIXED | MAP_ANONYMOUS, (u64)-1, 0);
  assert_int_equal((i64)ret, -EINVAL);
}

static void mmap_anon_succeeds_and_advances_base(void **state)
{
  (void)state;
  u64 base_before = g_proc.mmap_base;
  u64 ret         = sys_mmap(
      0, 0x1000, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0
  );
  assert_true((i64)ret >= 0);
  assert_true(g_lazy);
  /* mmap_base must have advanced */
  assert_true(g_proc.mmap_base > base_before);
}

static void mmap_alloc_fail_returns_enomem(void **state)
{
  (void)state;
  g_map_ok = false;
  u64 ret =
      sys_mmap(0, 0x1000, PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0);
  assert_int_equal((i64)ret, -ENOMEM);
}

static void mprotect_zero_length_is_noop(void **state)
{
  (void)state;
  u64 ret = sys_mprotect(0x1000, 0, PROT_READ, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
}


static void munmap_zero_length_is_noop(void **state)
{
  (void)state;
  u64 ret = sys_munmap(0x1000, 0, 0, 0, 0, 0);
  assert_int_equal((i64)ret, 0);
}


static void brk_zero_returns_current_break(void **state)
{
  (void)state;
  u64 brk = sys_brk(0, 0, 0, 0, 0, 0);
  assert_int_equal(brk, g_proc.program_break);
}

static void brk_below_current_noop(void **state)
{
  (void)state;
  /* addr < program_break: no shrink implemented, returns current */
  u64 brk = sys_brk(0x1000, 0, 0, 0, 0, 0);
  assert_int_equal(brk, g_proc.program_break);
}

/* sys_mmap: no proc -> ENOMEM */
static void mmap_no_proc_returns_enomem(void **state)
{
  (void)state;
  g_no_proc = true;
  u64 ret =
      sys_mmap(0, 0x1000, PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0);
  assert_int_equal((i64)ret, -ENOMEM);
}

/* sys_mmap MAP_FIXED with valid addr succeeds and does NOT advance mmap_base */
static void mmap_fixed_valid_addr_does_not_advance_base(void **state)
{
  (void)state;
  u64 base_before = g_proc.mmap_base;
  u64 ret         = sys_mmap(
      0x400000, 0x1000, PROT_READ | PROT_WRITE,
      MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0
  );
  assert_int_equal(ret, 0x400000);
  assert_int_equal(g_proc.mmap_base, base_before); /* base not moved */
}

static void mmap_fixed_unmaps_first(void **state)
{
  (void)state;
  u64 ret = sys_mmap(
      0x400000, 0x1000, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANONYMOUS,
      (u64)-1, 0
  );
  assert_int_equal(ret, 0x400000);
  assert_int_equal(g_unmapped_start, 0x400000);
  assert_int_equal(g_unmapped_pages, 1);
}


static void mmap_read_only_has_no_write_flag(void **state)
{
  (void)state;
  u64 ret =
      sys_mmap(0, 0x1000, PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0);
  assert_true((i64)ret >= 0);
  assert_int_equal(g_mapped_flags, VMM_USER);
}

/* The range covers every page that it touches */
static void mprotect_rounds_to_pages(void **state)
{
  (void)state;
  assert_int_equal(sys_mprotect(0x2010, 0x2000, PROT_READ, 0, 0, 0), 0);
  assert_int_equal(g_protected_start, 0x2000);
  assert_int_equal(g_protected_pages, 3);
  assert_false(g_protected_writable);
  sys_mprotect(0x2000, 1, PROT_READ | PROT_WRITE, 0, 0, 0);
  assert_int_equal(g_protected_pages, 1);
  assert_true(g_protected_writable);
}

static void munmap_rounds_to_pages(void **state)
{
  (void)state;
  assert_int_equal(sys_munmap(0x3000, 0x1001, 0, 0, 0, 0), 0);
  assert_int_equal(g_unmapped_start, 0x3000);
  assert_int_equal(g_unmapped_pages, 2);
}

/* sys_brk: no proc -> returns 0 */
static void brk_no_proc_returns_zero(void **state)
{
  (void)state;
  g_no_proc = true;
  u64 brk   = sys_brk(0, 0, 0, 0, 0, 0);
  assert_int_equal(brk, 0);
}

static void brk_without_memory_stays_at_current(void **state)
{
  (void)state;
  g_map_ok = false;
  u64 brk  = sys_brk(g_proc.program_break + PAGE_SIZE, 0, 0, 0, 0, 0);
  assert_int_equal(brk, 0x200000);
  assert_int_equal(g_proc.program_break, 0x200000);
}

static void brk_grow_succeeds(void **state)
{
  (void)state;
  u64 old_brk = g_proc.program_break;
  u64 new_brk = old_brk + PAGE_SIZE;
  u64 brk     = sys_brk(new_brk, 0, 0, 0, 0, 0);
  assert_int_equal(brk, new_brk);
  assert_int_equal(g_proc.program_break, new_brk);
}

/* sys_mmap: aligned_len wraps (huge length) -> -ENOMEM */
static void mmap_aligned_len_overflow_enomem(void **state)
{
  (void)state;
  /* length near UINT64_MAX -> page_align_up wraps -> aligned_len < length */
  u64 ret = sys_mmap(
      0, (u64)-1ULL, PROT_READ, MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0
  );
  assert_int_equal((i64)ret, -ENOMEM);
}

/* sys_mmap: end overflows or exceeds USER_SPACE_END -> -ENOMEM */
static void mmap_end_overflow_enomem(void **state)
{
  (void)state;
  /* Use MAP_FIXED with a very high addr so base+len > USER_SPACE_END */
  u64 ret = sys_mmap(
      USER_SPACE_END - 0x1000, 0x10000, PROT_READ,
      MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE, (u64)-1, 0
  );
  assert_int_equal((i64)ret, -ENOMEM);
}

static i64 map_file(u64 length, u64 prot, u64 flags, u64 fd, u64 offset)
{
  return sys_mmap(0, length, prot, flags, fd, offset);
}

static void mmap_checks_the_file(void **state)
{
  (void)state;
  assert_int_equal(map_file(1, PROT_READ, MAP_PRIVATE, 9, 0), -EBADF);
  assert_int_equal(map_file(1, PROT_READ, MAP_PRIVATE, (u64)-1, 0), -EBADF);
  assert_int_equal(map_file(1, PROT_READ, MAP_PRIVATE, 3, 0x42), -EINVAL);
  g_file_flags = O_WRONLY;
  assert_int_equal(map_file(1, PROT_READ, MAP_PRIVATE, 3, 0), -EACCES);
  g_file_flags = O_RDWR;
  g_file_type  = VFS_DIRECTORY;
  assert_int_equal(map_file(1, PROT_READ, MAP_PRIVATE, 3, 0), -ENODEV);
  assert_int_equal(g_proc.mmap_base, 0x100000);
}

/* The writes would never reach the file */
static void mmap_refuses_a_shared_writable_file(void **state)
{
  (void)state;
  static u8 page[PAGE_SIZE];
  g_phys       = (u64)page;
  g_file_flags = O_RDWR;
  u64 rw       = PROT_READ | PROT_WRITE;
  assert_int_equal(map_file(1, rw, MAP_SHARED, 3, 0), -ENODEV);
  assert_int_equal(map_file(1, PROT_READ, MAP_SHARED, 3, 0), 0x100000);
}

static void mmap_reads_the_file_up_to_its_end(void **state)
{
  (void)state;
  static u8 page[PAGE_SIZE];
  g_phys      = (u64)page;
  g_file_size = 10;
  assert_int_equal(map_file(0x2000, PROT_READ, MAP_PRIVATE, 3, 0), 0x100000);
  assert_false(g_lazy);
  assert_int_equal(page[9], 'f');
  assert_int_equal(page[10], 0);
  assert_int_equal(g_file_reads, 2);
}

static void mmap_undoes_a_failed_read(void **state)
{
  (void)state;
  static u8 page[PAGE_SIZE];
  g_phys       = (u64)page;
  g_file_error = -EIO;
  assert_int_equal(map_file(0x2000, PROT_READ, MAP_PRIVATE, 3, 0), -EIO);
  assert_int_equal(g_unmapped_start, 0x100000);
  assert_int_equal(g_unmapped_pages, 2);
  assert_int_equal(g_proc.mmap_base, 0x100000);
}

static void mmap_stays_below_the_stack(void **state)
{
  (void)state;
  u64 flags = MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE;
  u64 last  = USER_STACK_BASE - PAGE_SIZE;
  assert_int_equal(sys_mmap(last, 0x1000, PROT_READ, flags, 0, 0), last);
  assert_int_equal(sys_mmap(last, 0x1001, PROT_READ, flags, 0, 0), -ENOMEM);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      /* page_align_down */
      cmocka_unit_test(align_down_already_aligned),
      cmocka_unit_test(align_down_truncates),
      cmocka_unit_test(align_down_zero),
      /* page_align_up */
      cmocka_unit_test(align_up_already_aligned),
      cmocka_unit_test(align_up_rounds_up),
      cmocka_unit_test(align_up_zero),
      /* build_vmm_flags */
      cmocka_unit_test(build_flags_read_only),
      cmocka_unit_test(build_flags_read_write),
      cmocka_unit_test(build_flags_no_prot),
      /* sys_mmap */
      cmocka_unit_test_setup(mmap_zero_length_einval, setup),
      cmocka_unit_test_setup(mmap_fixed_addr_zero_einval, setup),
      cmocka_unit_test_setup(mmap_anon_succeeds_and_advances_base, setup),
      cmocka_unit_test_setup(mmap_alloc_fail_returns_enomem, setup),
      /* sys_mprotect */
      cmocka_unit_test_setup(mprotect_zero_length_is_noop, setup),
      /* sys_munmap */
      cmocka_unit_test_setup(munmap_zero_length_is_noop, setup),
      /* sys_mmap extra paths */
      cmocka_unit_test_setup(mmap_no_proc_returns_enomem, setup),
      cmocka_unit_test_setup(
          mmap_fixed_valid_addr_does_not_advance_base, setup
      ),
      cmocka_unit_test_setup(
          mmap_fixed_unmaps_first, setup
      ),
      cmocka_unit_test_setup(mmap_read_only_has_no_write_flag, setup),
      /* sys_mprotect extra */
      cmocka_unit_test_setup(mprotect_rounds_to_pages, setup),
      /* sys_munmap extra */
      cmocka_unit_test_setup(munmap_rounds_to_pages, setup),
      /* sys_brk */
      cmocka_unit_test_setup(brk_zero_returns_current_break, setup),
      cmocka_unit_test_setup(brk_below_current_noop, setup),
      cmocka_unit_test_setup(brk_no_proc_returns_zero, setup),
      cmocka_unit_test_setup(brk_without_memory_stays_at_current, setup),
      cmocka_unit_test_setup(brk_grow_succeeds, setup),
      cmocka_unit_test_setup(mmap_aligned_len_overflow_enomem, setup),
      cmocka_unit_test_setup(mmap_end_overflow_enomem, setup),
      cmocka_unit_test_setup(mmap_checks_the_file, setup),
      cmocka_unit_test_setup(mmap_refuses_a_shared_writable_file, setup),
      cmocka_unit_test_setup(mmap_reads_the_file_up_to_its_end, setup),
      cmocka_unit_test_setup(mmap_undoes_a_failed_read, setup),
      cmocka_unit_test_setup(mmap_stays_below_the_stack, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
