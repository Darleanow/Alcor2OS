/* Unit tests for Virtual Memory Manager (vmm.c) */

#include "test_common.h"

#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/types.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *mock_pmm_pages[8192];
static int   mock_pmm_count      = 0;
static bool  mock_pmm_fail       = false;
static int   mock_pmm_fail_on    = -1; /* -1=never; N=fail on Nth call */
static int   mock_pmm_call_count = 0;
static int   mock_pmm_free_count = 0;

void        *pmm_alloc(void)
{
  mock_pmm_call_count++;
  if(mock_pmm_fail)
    return NULL;
  if(mock_pmm_fail_on > 0 && mock_pmm_call_count == mock_pmm_fail_on)
    return NULL;
  void *ptr = aligned_alloc(4096, 4096);
  if(!ptr)
    return NULL;
  memset(ptr, 0, 4096);
  mock_pmm_pages[mock_pmm_count++] = ptr;
  return ptr;
}

static void *keep_page; /* has another owner */
void         pmm_free(void *addr)
{
  mock_pmm_free_count++;
  if(addr == keep_page)
    return;
  for(int i = 0; i < mock_pmm_count; i++) {
    if(mock_pmm_pages[i] == addr) {
      mock_pmm_pages[i] = NULL;
      break;
    }
  }
  free(addr);
}

static void *shared_page; /* the one that has a second owner */
static int   shares;
void         pmm_share(void *addr)
{
  shared_page = addr;
  shares++;
}
bool pmm_is_shared(const void *addr)
{
  return addr == shared_page;
}
static u64 free_memory;
u64        pmm_get_free(void)
{
  return free_memory;
}

u64 fake_cr3 = 0;
u64 cpu_read_cr3(void)
{
  return fake_cr3;
}
void cpu_write_cr3(u64 pml4_phys)
{
  fake_cr3 = pml4_phys;
}
static int g_invlpg_count;
void       cpu_invlpg(u64 virt)
{
  (void)virt;
  g_invlpg_count++;
}

/* Include source for testing statics */
#include "../../src/mm/vmm.c"

static void vmm_map(u64 virt, u64 phys, u64 flags)
{
  vmm_map_in(fake_cr3, virt, phys, flags);
}

static u64 entry_of(u64 pml4, u64 virt)
{
  const u64 *entry = find_entry(pml4, virt, false);
  return entry ? *entry : 0;
}

static int setup(void **state)
{
  (void)state;
  mock_pmm_count      = 0;
  mock_pmm_fail       = false;
  mock_pmm_fail_on    = -1;
  mock_pmm_call_count = 0;
  mock_pmm_free_count = 0;
  keep_page           = NULL;
  fake_cr3            = 0;
  g_invlpg_count      = 0;
  kernel_pml4         = NULL;
  hhdm                = 0;
  shared_page         = NULL;
  shares              = 0;
  free_memory         = 64 * PAGE_SIZE;
  return 0;
}

static void test_vmm_clear_user_mappings(void **state)
{
  (void)state;
  void *dummy_kernel = pmm_alloc();
  kernel_pml4        = (u64 *)dummy_kernel;

  u64   pml4      = vmm_create_address_space();
  void *user_page = pmm_alloc();
  vmm_map_in(pml4, 0x1000, (u64)user_page, VMM_PRESENT | VMM_USER);

  vmm_clear_user_mappings(pml4);

  u64 *pml4_ptr = (u64 *)pml4;
  assert_int_equal(pml4_ptr[0], 0);
}

static void test_vmm_clone_shares_until_a_write(void **state)
{
  (void)state;
  kernel_pml4 = pmm_alloc();
  u64 parent  = vmm_create_address_space();
  u8 *data    = pmm_alloc();
  u8 *text    = pmm_alloc();
  u8 *device  = pmm_alloc();
  strcpy((char *)data, "hello");
  vmm_map_in(parent, 0x2000, (u64)data, VMM_WRITE | VMM_USER);
  vmm_map_in(parent, 0x3000, (u64)text, VMM_USER);
  vmm_map_in(parent, 0x4000, (u64)device, VMM_WRITE | VMM_USER | VMM_MMIO);

  fake_cr3  = parent;
  u64 child = vmm_clone_address_space(parent);
  assert_true(child != 0 && child != parent);
  assert_int_equal(shares, 2); /* not the device */
  assert_int_equal(entry_of(child, 0x4000), entry_of(parent, 0x4000));
  assert_int_equal(entry_of(child, 0x3000), entry_of(parent, 0x3000));
  assert_int_equal(entry_of(child, 0x2000), entry_of(parent, 0x2000));
  assert_true(entry_of(parent, 0x2000) & VMM_COW);
  assert_false(vmm_is_user_writable(0x2000));
  assert_true(vmm_is_user_writable(0x4000));

  /* The child writes: it gets a copy */
  shared_page = data;
  fake_cr3    = child;
  assert_false(vmm_handle_fault(0x2000, false));
  assert_false(vmm_handle_fault(0x3000, true));
  int frees = mock_pmm_free_count;
  mock_pmm_fail = true;
  assert_false(vmm_handle_fault(0x2000, true));
  mock_pmm_fail = false;
  keep_page = data;
  assert_true(vmm_handle_fault(0x2000, true));
  assert_int_equal(mock_pmm_free_count, frees + 1);
  assert_true(vmm_is_user_writable(0x2000));
  assert_true(vmm_get_phys(0x2000) != (u64)data);
  assert_string_equal((char *)vmm_get_phys(0x2000), "hello");

  /* The parent is now alone: it keeps the page */
  shared_page = NULL;
  fake_cr3    = parent;
  assert_true(vmm_handle_fault(0x2000, true));
  assert_int_equal(vmm_get_phys(0x2000), (u64)data);
  assert_true(vmm_is_user_writable(0x2000));
}

static void test_vmm_create_address_space(void **state)
{
  (void)state;
  void *dummy_kernel = pmm_alloc();
  kernel_pml4        = (u64 *)dummy_kernel;
  kernel_pml4[256]   = 0x1234 | VMM_PRESENT;

  u64 new_pml4 = vmm_create_address_space();
  assert_true(new_pml4 != 0);

  u64 *pml4_ptr = (u64 *)new_pml4;
  assert_int_equal(pml4_ptr[0], 0);                      /* user empty */
  assert_int_equal(pml4_ptr[256], 0x1234 | VMM_PRESENT); /* kernel linked */
}

static void test_vmm_destroy_user_mappings(void **state)
{
  (void)state;
  void *dummy_kernel = pmm_alloc();
  kernel_pml4        = (u64 *)dummy_kernel;

  u64   pml4      = vmm_create_address_space();
  void *user_page = pmm_alloc();
  vmm_map_in(pml4, 0x1000, (u64)user_page, VMM_PRESENT | VMM_USER);

  int initial_free = mock_pmm_free_count;
  vmm_destroy_user_mappings(pml4);
  assert_true(mock_pmm_free_count > initial_free);
}

static void test_vmm_get_phys(void **state)
{
  (void)state;
  void *dummy_pml4 = pmm_alloc();
  fake_cr3         = (u64)dummy_pml4;

  void *phys_page = pmm_alloc();
  vmm_map(0x4000, (u64)phys_page, VMM_PRESENT | VMM_WRITE);

  assert_false(vmm_is_user_writable(0x4000));
  vmm_map(0x5000, (u64)phys_page, VMM_USER | VMM_WRITE);
  assert_true(vmm_is_user_writable(0x5ffc));
  assert_false(vmm_is_user_writable(0x6000));

  /* Exact base */
  u64 phys = vmm_get_phys(0x4000);
  assert_int_equal(phys, (u64)phys_page);

  /* Unmapped address returns 0 */
  u64 unmapped = vmm_get_phys(0x8000);
  assert_int_equal(unmapped, 0);

  /* Offset within the page is preserved */
  u64 phys_off = vmm_get_phys(0x4042);
  assert_int_equal(phys_off, (u64)phys_page + 0x042);
}

static void test_vmm_is_user_ptr(void **state)
{
  (void)state;
  assert_true(vmm_is_user_ptr((void *)0x1000));
  assert_true(vmm_is_user_ptr((void *)0x1005)); /* unaligned */
  assert_false(vmm_is_user_ptr((void *)USER_SPACE_END));
  assert_false(vmm_is_user_ptr((void *)0xFFFFFF8000000000)); /* kernel */
  assert_true(vmm_is_user_ptr(NULL)); /* NULL < USER_SPACE_END */
}

static void test_vmm_is_user_range(void **state)
{
  (void)state;
  assert_true(vmm_is_user_range((void *)0x1000, 0x1000));
  assert_false(
      vmm_is_user_range((void *)(USER_SPACE_END - 0x1000), 0x2000)
  ); /* crosses boundary */
  assert_false(vmm_is_user_range((void *)0xFFFFFF8000000000, 0x1000));
  assert_false(
      vmm_is_user_range((void *)0x1000, 0xFFFFFFFFFFFFFFFF)
  );                                              /* overflow */
  assert_true(vmm_is_user_range((void *)0x0, 0)); /* zero-length always in */
}

static void test_vmm_map(void **state)
{
  (void)state;
  void *dummy_pml4 = pmm_alloc();
  fake_cr3         = (u64)dummy_pml4;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  void *phys_page = pmm_alloc();
  vmm_map(0x1000, (u64)phys_page, VMM_PRESENT | VMM_WRITE);

  u64 resolved_phys = vmm_get_phys(0x1000);
  assert_int_equal(resolved_phys, (u64)phys_page);
}

static void test_vmm_map_in_fail(void **state)
{
  (void)state;
  u64 pml4_phys = (u64)pmm_alloc();

  mock_pmm_fail = true;
  bool success  = vmm_map_in(pml4_phys, 0x2000, 0x1234000, VMM_PRESENT);
  assert_false(success);
  mock_pmm_fail = false;
}

static void test_vmm_map_range_alloc(void **state)
{
  (void)state;
  void *dummy_pml4 = pmm_alloc();
  fake_cr3         = (u64)dummy_pml4;

  /* count=0 is a valid no-op */
  assert_true(vmm_map_range_alloc(0x5000, 0, VMM_PRESENT | VMM_WRITE));

  /* Map 3 pages */
  bool success = vmm_map_range_alloc(0x5000, 3, VMM_PRESENT | VMM_WRITE);
  assert_true(success);
  assert_true(vmm_get_phys(0x5000) != 0);
  assert_true(vmm_get_phys(0x6000) != 0);
  assert_true(vmm_get_phys(0x7000) != 0);
  assert_true(vmm_get_phys(0x8000) == 0); /* not mapped */

  /* Allocation failure stops early */
  mock_pmm_fail = true;
  success       = vmm_map_range_alloc(0x9000, 1, VMM_PRESENT);
  assert_false(success);
  mock_pmm_fail = false;
}

static void test_vmm_unmap_range(void **state)
{
  (void)state;
  fake_cr3      = (u64)pmm_alloc();
  void *device  = pmm_alloc();
  /* On both sides of a table, with a hole of one table after them */
  assert_true(vmm_map_range_alloc(0x1FF000, 2, VMM_USER));
  vmm_map(0x201000, (u64)device, VMM_USER | VMM_MMIO);
  assert_true(vmm_map_range_lazy(0x600000, 1, VMM_USER));

  int frees = mock_pmm_free_count;
  vmm_unmap_range(0x1FE000, 0x403);
  /* Two pages, not the device, and the three tables */
  assert_int_equal(mock_pmm_free_count, frees + 5);
  assert_int_equal(g_invlpg_count, 6);
  assert_int_equal(vmm_get_phys(0x1FF000), 0);
  assert_int_equal(vmm_get_phys(0x200000), 0);
  assert_int_equal(vmm_get_phys(0x201000), 0);
  assert_int_equal(entry_of(fake_cr3, 0x600000), 0);

  vmm_unmap_range(0x1FE000, 0x403); /* again */
  assert_int_equal(mock_pmm_free_count, frees + 5);

  /* A table with another page stays */
  assert_true(vmm_map_range_alloc(0x1000, 2, VMM_USER));
  vmm_unmap_range(0x1000, 1);
  assert_true(vmm_get_phys(0x2000) != 0);
}

static void test_vmm_lazy_page_comes_at_the_first_access(void **state)
{
  (void)state;
  fake_cr3 = (u64)pmm_alloc();
  assert_false(vmm_map_range_lazy(0x1000, 65, VMM_USER)); /* 64 are free */
  assert_true(vmm_map_range_lazy(0x1000, 10, VMM_USER | VMM_WRITE));
  assert_int_equal(vmm_get_phys(0x2000), 0);
  assert_true(vmm_handle_fault(0x2008, false));
  assert_true(vmm_is_user_writable(0x2000));
  assert_int_equal(*(u64 *)vmm_get_phys(0x2000), 0);
  /* With its neighbours, up to a multiple of 32 KiB */
  assert_int_equal(vmm_get_phys(0), 0);
  assert_true(vmm_is_user_writable(0x7000));
  assert_int_equal(vmm_get_phys(0x8000), 0);

  mock_pmm_fail = true;
  assert_false(vmm_handle_fault(0x8000, true));
  mock_pmm_fail = false;
  assert_false(vmm_handle_fault(0xB000, true));         /* after the end */
  assert_false(vmm_handle_fault(0x40000000, true));     /* no table */
  assert_false(vmm_handle_fault(USER_SPACE_END, true)); /* kernel */
}

static void test_vmm_protect_range(void **state)
{
  (void)state;
  fake_cr3 = (u64)pmm_alloc();
  vmm_map_range_alloc(0x1000, 2, VMM_USER | VMM_WRITE);
  vmm_map_range_lazy(0x3000, 1, VMM_USER | VMM_WRITE);
  vmm_protect_range(0x1000, 0x500, false);
  assert_false(vmm_is_user_writable(0x1000));
  assert_true(vmm_handle_fault(0x3000, false));
  assert_false(vmm_is_user_writable(0x3000));

  /* A shared page is still copied first */
  shared_page = (void *)vmm_get_phys(0x2000);
  vmm_protect_range(0x1000, 4, true);
  assert_true(vmm_is_user_writable(0x1000));
  assert_false(vmm_is_user_writable(0x2000));
  assert_true(entry_of(fake_cr3, 0x2000) & VMM_COW);
}

static void test_vmm_map_pd_fail(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* The PDPT is allocated, not the PD */
  mock_pmm_fail_on    = 2;
  mock_pmm_call_count = 0;
  vmm_map(0x8000, 0x1234000, VMM_PRESENT);
  mock_pmm_fail_on = -1;

  assert_int_equal(vmm_get_phys(0x8000), 0);
}

static void test_vmm_map_pt_fail(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* The PDPT and the PD are allocated, not the PT */
  mock_pmm_fail_on    = 3;
  mock_pmm_call_count = 0;
  vmm_map(0x9000, 0x1234000, VMM_PRESENT);
  mock_pmm_fail_on = -1;

  assert_int_equal(vmm_get_phys(0x9000), 0);
}


static void test_vmm_get_phys_pd_missing(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);

  /* Map only one page so pdpt exists but pd is missing for another address */
  void *phys = pmm_alloc();
  vmm_map(0x1000, (u64)phys, VMM_PRESENT);
  fake_cr3 = (u64)kernel_pml4;

  /* A different pd_idx -> get_next_level(pdpt, pdpt_idx, false) = NULL ->
   * return 0 */
  u64 r = vmm_get_phys(0x40000000); /* different pdpt entry */
  assert_int_equal(r, 0);
}

static void test_vmm_create_address_space_oom(void **state)
{
  (void)state;
  mock_pmm_fail = true;
  u64 r         = vmm_create_address_space();
  assert_int_equal(r, 0);
  mock_pmm_fail = false;
}

static void test_vmm_map_in_pd_fail(void **state)
{
  (void)state;
  u64 pml4_phys = (u64)pmm_alloc();

  /* pdpt succeeds (call 1), pd fails (call 2) -> vmm_map_in returns false */
  mock_pmm_fail_on    = 2;
  mock_pmm_call_count = 0;
  bool ok             = vmm_map_in(pml4_phys, 0xB000, 0x5678000, VMM_PRESENT);
  assert_false(ok);
  mock_pmm_fail_on = -1;
}

static void test_vmm_map_in_pt_fail(void **state)
{
  (void)state;
  u64 pml4_phys = (u64)pmm_alloc();

  /* pdpt ok (1), pd ok (2), pt fails (3) -> returns false */
  mock_pmm_fail_on    = 3;
  mock_pmm_call_count = 0;
  bool ok             = vmm_map_in(pml4_phys, 0xC000, 0x9ABC000, VMM_PRESENT);
  assert_false(ok);
  mock_pmm_fail_on = -1;
}

static void test_vmm_map_range_already_present_skip(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* Map a page, then map_range over the same address - it should skip */
  void *phys = pmm_alloc();
  vmm_map(0xD000, (u64)phys, VMM_PRESENT);
  bool ok = vmm_map_range_alloc(0xD000, 1, VMM_PRESENT | VMM_WRITE);
  assert_true(ok);
  assert_int_equal(vmm_get_phys(0xD000), (u64)phys);
}


static void test_vmm_map_promotes_to_user(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  void *phys = pmm_alloc();

  /* First map without VMM_USER */
  vmm_map(0x5000, (u64)phys, VMM_PRESENT | VMM_WRITE);

  assert_false(vmm_is_user_writable(0x5000));
  vmm_map(0x5000, (u64)phys, VMM_PRESENT | VMM_WRITE | VMM_USER);

  assert_true(vmm_is_user_writable(0x5000));
  assert_int_equal(vmm_get_phys(0x5000), (u64)phys);
}

static void test_vmm_map_pmm_fail_mid_walk(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* Fail pmm_alloc on next call - vmm_map's get_next_level will return NULL
   * and vmm_map early-returns */
  mock_pmm_fail = true;
  vmm_map(0x7000, 0x1234000, VMM_PRESENT);
  mock_pmm_fail = false;

  /* Address should not be mapped */
  assert_int_equal(vmm_get_phys(0x7000), 0);
}

/* vmm_map_range_alloc: PDPT allocation fails -> returns false */
static void test_vmm_map_range_pdpt_fail(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* vmm_map_range_alloc maps page 0x1000_0000 (different PML4 entry).
   * Fail the PDPT alloc (2nd pmm call for the walk) */
  mock_pmm_fail_on    = 2;
  mock_pmm_call_count = 0;
  bool ok = vmm_map_range_alloc(0x40000000ULL, 1, VMM_PRESENT | VMM_USER);
  assert_false(ok);
  mock_pmm_fail_on = -1;
}

/* vmm_map_range_alloc: PD allocation fails -> returns false */
static void test_vmm_map_range_pd_fail(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  mock_pmm_fail_on    = 3; /* fail PD alloc */
  mock_pmm_call_count = 0;
  bool ok = vmm_map_range_alloc(0x40000000ULL, 1, VMM_PRESENT | VMM_USER);
  assert_false(ok);
  mock_pmm_fail_on = -1;
}

/* vmm_clone_address_space: vmm_create_address_space returns 0 -> returns 0 */
static void test_vmm_clone_create_fail(void **state)
{
  (void)state;
  /* Make vmm_create_address_space fail by making the first pmm_alloc for it
   * fail */
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  mock_pmm_fail =
      true; /* all pmm_alloc fail -> create_address_space returns 0 */
  u64 dst = vmm_clone_address_space((u64)kernel_pml4);
  assert_int_equal(dst, 0);
  mock_pmm_fail = false;
}

/* Without memory, a fork leaves nothing behind it */
static void test_vmm_clone_pmm_fail(void **state)
{
  (void)state;
  fake_cr3 = (u64)pmm_alloc();
  vmm_init(0);
  vmm_map(0x1000, (u64)pmm_alloc(), VMM_USER | VMM_WRITE);

  /* The PML4, then one table of each level */
  for(int call = 2; call <= 4; call++) {
    mock_pmm_free_count = 0;
    mock_pmm_call_count = 0;
    mock_pmm_fail_on    = call;
    assert_int_equal(vmm_clone_address_space(fake_cr3), 0);
    assert_int_equal(mock_pmm_free_count, call - 1);
  }
}


static void test_vmm_map_range_pml4_fail(void **state)
{
  (void)state;
  void *pml4_raw = pmm_alloc();
  fake_cr3       = (u64)pml4_raw;
  vmm_init(0);
  fake_cr3 = (u64)kernel_pml4;

  /* Fail first pmm_alloc in map_range (PDPT for pml4_idx) */
  mock_pmm_call_count = 0;
  mock_pmm_fail_on    = 1;
  bool ok = vmm_map_range_alloc(0x40000000ULL, 1, VMM_PRESENT | VMM_USER);
  assert_false(ok);
  mock_pmm_fail_on = -1;
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(test_vmm_clear_user_mappings, setup),
      cmocka_unit_test_setup(test_vmm_clone_shares_until_a_write, setup),
      cmocka_unit_test_setup(test_vmm_create_address_space, setup),
      cmocka_unit_test_setup(test_vmm_destroy_user_mappings, setup),
      cmocka_unit_test_setup(test_vmm_get_phys, setup),
      cmocka_unit_test_setup(test_vmm_is_user_ptr, setup),
      cmocka_unit_test_setup(test_vmm_is_user_range, setup),
      cmocka_unit_test_setup(test_vmm_map, setup),
      cmocka_unit_test_setup(test_vmm_map_in_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_range_alloc, setup),
      cmocka_unit_test_setup(test_vmm_unmap_range, setup),
      cmocka_unit_test_setup(test_vmm_lazy_page_comes_at_the_first_access, setup),
      cmocka_unit_test_setup(test_vmm_protect_range, setup),
      cmocka_unit_test_setup(test_vmm_map_promotes_to_user, setup),
      cmocka_unit_test_setup(test_vmm_map_pmm_fail_mid_walk, setup),
      cmocka_unit_test_setup(test_vmm_map_pd_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_pt_fail, setup),
      cmocka_unit_test_setup(test_vmm_get_phys_pd_missing, setup),
      cmocka_unit_test_setup(test_vmm_create_address_space_oom, setup),
      cmocka_unit_test_setup(test_vmm_map_in_pd_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_in_pt_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_range_already_present_skip, setup),
      cmocka_unit_test_setup(test_vmm_map_range_pdpt_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_range_pd_fail, setup),
      cmocka_unit_test_setup(test_vmm_clone_create_fail, setup),
      cmocka_unit_test_setup(test_vmm_clone_pmm_fail, setup),
      cmocka_unit_test_setup(test_vmm_map_range_pml4_fail, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
