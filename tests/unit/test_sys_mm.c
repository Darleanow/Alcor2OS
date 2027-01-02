#include "test_common.h"
#include <alcor2/drivers/console.h>
#include "user_mocks.h"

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

i64  vfs_seek(i64 fd, i64 off, int w)
{
  (void)fd;
  (void)off;
  (void)w;
  return 0;
}
static bool g_vfs_read_ok = false;
static int  g_vfs_reads   = 0;
i64         vfs_read(i64 fd, void *b, u64 n)
{
  (void)fd;
  (void)b;
  g_vfs_reads++;
  if(!g_vfs_read_ok || n == 0)
    return 0;
  return (i64)n; /* pretend we read n bytes */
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
  g_vfs_reads          = 0;
  g_vfs_read_ok        = false;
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

static void mmap_file_unaligned_offset_einval(void **state)
{
  (void)state;
  /* non-anonymous with non-page-aligned offset */
  u64 ret = sys_mmap(0, 0x1000, PROT_READ, MAP_PRIVATE, 3, 0x42);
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

/* sys_mmap file-backed: fill_file_backed_pages called */
static void mmap_file_backed_reads_data(void **state)
{
  (void)state;
  g_phys        = 0x5000; /* backing page for reads */
  g_vfs_read_ok = true;
  /* fd=3, page-aligned offset, non-anonymous */
  u64 ret = sys_mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE, 3, 0x0000);
  assert_true((i64)ret >= 0);
}


/* sys_mmap fd=-1 forces anonymous regardless of MAP_PRIVATE */
static void mmap_fd_minus1_is_anonymous(void **state)
{
  (void)state;
  u64 ret =
      sys_mmap(0, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE, (u64)-1, 0);
  assert_true((i64)ret >= 0);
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

/* sys_mmap: file-backed with non-page-aligned offset -> -EINVAL */
static void mmap_file_unaligned_offset_einval2(void **state)
{
  (void)state;
  /* fd=3 (not -1), offset=1 (not page-aligned) -> EINVAL */
  u64 ret = sys_mmap(0, 0x1000, PROT_READ, MAP_PRIVATE, 3, 1);
  assert_int_equal((i64)ret, -EINVAL);
}

/* A file shorter than its mapping: the read stops at its end */
static void fill_file_backed_vfs_read_zero_breaks(void **state)
{
  (void)state;
  g_phys        = 0x1000;
  g_vfs_read_ok = false;
  u64 ret = sys_mmap(0, 0x2000, PROT_READ | PROT_WRITE, MAP_PRIVATE, 3, 0);
  assert_int_equal(ret, 0x100000);
  assert_int_equal(g_vfs_reads, 1);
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
      cmocka_unit_test_setup(mmap_file_unaligned_offset_einval, setup),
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
      cmocka_unit_test_setup(mmap_file_backed_reads_data, setup),
      cmocka_unit_test_setup(mmap_fd_minus1_is_anonymous, setup),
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
      cmocka_unit_test_setup(mmap_file_unaligned_offset_einval2, setup),
      cmocka_unit_test_setup(fill_file_backed_vfs_read_zero_breaks, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
