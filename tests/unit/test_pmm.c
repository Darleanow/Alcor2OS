/* Unit tests for Physical Memory Manager (pmm.c) */

#include "test_common.h"

#include <alcor2/limine.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/types.h>

#include <stdlib.h>
#include <string.h>

#define ALL_BITS_SET 0xFFFFFFFFFFFFFFFFULL

void *kmemset(void *dst, int value, u64 n)
{
  return memset(dst, value, n);
}
void kzero(void *dst, u64 n)
{
  memset(dst, 0, n);
}

#include "../../src/mm/pmm.c"

/* Helper to setup a basic environment */
static void *fake_hhdm = NULL;

static int   setup_empty(void **state)
{
  (void)state;
  if(fake_hhdm)
    free(fake_hhdm);
  fake_hhdm = malloc(1024 * 1024 * 32); /* 32 MB fake memory */
  memset(fake_hhdm, 0, 1024 * 1024 * 32);
  return 0;
}

static int teardown(void **state)
{
  (void)state;
  if(fake_hhdm) {
    free(fake_hhdm);
    fake_hhdm = NULL;
  }
  return 0;
}

/* pmm_init with a valid memory map */
static void test_pmm_init_success(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 =
      {.base = 0x100000, .length = 0x200000, .type = LIMINE_MEMMAP_USABLE};
  struct limine_memmap_entry e2 =
      {.base = 0x300000, .length = 0x100000, .type = LIMINE_MEMMAP_RESERVED};
  struct limine_memmap_entry   *entries[] = {&e1, &e2};
  struct limine_memmap_response memmap = {.entry_count = 2, .entries = entries};

  /* We fake HHDM offset to point to our fake memory minus 0x100000 so e1.base +
   * hhdm = fake_hhdm */
  u64 hhdm_offset = (u64)fake_hhdm - 0x100000;

  pmm_init(&memmap, hhdm_offset);

  /* The reserved region does not count */
  assert_int_equal(total_pages, 0x300000 / PAGE_SIZE);

  /* One bit per page, at the start of the first usable region */
  assert_int_equal(bitmap_size, 96);
  assert_non_null(bitmap);
  assert_true((u64)bitmap == (u64)fake_hhdm);

  /* 512 usable pages, minus the one holding the tables */
  assert_int_equal(free_pages, 511);
  assert_int_equal(pmm_get_free(), 511 * PAGE_SIZE);
}

static void test_pmm_free(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 = {
      .base   = 0x100000,
      .length = PAGE_SIZE * 100,
      .type   = LIMINE_MEMMAP_USABLE
  };
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;
  pmm_init(&memmap, hhdm_offset);

  /* Freeing a page that is within bounds but already free should be a no-op */
  u64 free_before = free_pages;
  pmm_free((void *)(0x101000)); /* This is page 257, which is free */
  assert_int_equal(free_pages, free_before);

  /* Freeing an allocated page */
  void *ptr = pmm_alloc();
  assert_non_null(ptr);
  assert_int_equal(free_pages, free_before - 1);
  pmm_free(ptr);
  assert_int_equal(free_pages, free_before);

  /* Freeing past the end of memory is ignored */
  pmm_free((void *)0xFFFFFFFF00000000ULL);
  pmm_free_pages((void *)0xFFFFFFFF00000000ULL, 2);
  assert_int_equal(free_pages, free_before);
}

/* pmm_alloc_pages with exact count */
static void test_pmm_alloc_pages(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 = {
      .base   = 0x100000,
      .length = PAGE_SIZE * 10,
      .type   = LIMINE_MEMMAP_USABLE
  };
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;
  pmm_init(&memmap, hhdm_offset);

  /* The first of the 10 pages holds the bitmap */
  assert_int_equal(free_pages, 9);

  void *ptr = pmm_alloc_pages(5);
  assert_non_null(ptr);
  assert_int_equal((u64)ptr, 257 * PAGE_SIZE);
  assert_int_equal(free_pages, 4);

  void *ptr2 = pmm_alloc_pages(5);
  assert_null(ptr2); // Only 4 pages left

  void *ptr3 = pmm_alloc_pages(4);
  assert_non_null(ptr3);
  assert_int_equal((u64)ptr3, 262 * PAGE_SIZE);
  assert_int_equal(free_pages, 0);

  pmm_free_pages(ptr, 5);
  assert_int_equal(free_pages, 5);
}

/* pmm_init with no usable memory */
static void test_pmm_init_no_usable(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 =
      {.base = 0x100000, .length = 0x200000, .type = LIMINE_MEMMAP_RESERVED};
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};

  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;

  bitmap = NULL;
  pmm_init(&memmap, hhdm_offset);
  assert_int_equal(free_pages, 0);
  assert_null(pmm_alloc());
}

static void test_pmm_get_total(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 =
      {.base = 0x100000, .length = PAGE_SIZE * 8, .type = LIMINE_MEMMAP_USABLE};
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;
  pmm_init(&memmap, hhdm_offset);

  u64 total = pmm_get_total();
  assert_true(total > 0);
  assert_int_equal(total, total_pages * PAGE_SIZE);
}

static void test_pmm_alloc_exhausts_then_fails(void **state)
{
  (void)state;
  /* Only 1 page usable; alloc it, then alloc should return NULL via
   * free_pages==0 path */
  struct limine_memmap_entry e1 =
      {.base = 0x100000, .length = PAGE_SIZE * 2, .type = LIMINE_MEMMAP_USABLE};
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;
  pmm_init(&memmap, hhdm_offset);

  /* Drain all free pages */
  void *p;
  while(free_pages > 0 && (p = pmm_alloc()) != NULL)
    ;

  /* Now alloc should return NULL via the free_pages==0 branch */
  assert_null(pmm_alloc());
}

/* The search starts at the lowest free page, wherever it was freed */
static void test_pmm_alloc_reuses_low_pages(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 = {
      .base   = 0x100000,
      .length = PAGE_SIZE * 400,
      .type   = LIMINE_MEMMAP_USABLE
  };
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  pmm_init(&memmap, (u64)fake_hhdm - 0x100000);

  void *first = pmm_alloc();
  for(int i = 0; i < 300; i++)
    assert_non_null(pmm_alloc());
  pmm_free(first);
  assert_ptr_equal(pmm_alloc(), first);
  assert_ptr_equal(pmm_alloc(), (u8 *)first + 301 * PAGE_SIZE);
}

static void test_pmm_shared_page_waits_for_its_last_owner(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 =
      {.base = 0x100000, .length = PAGE_SIZE * 4, .type = LIMINE_MEMMAP_USABLE};
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  pmm_init(&memmap, (u64)fake_hhdm - 0x100000);

  void *page   = pmm_alloc();
  u64   before = free_pages;
  assert_false(pmm_is_shared(page));
  pmm_share(page);
  assert_true(pmm_is_shared(page));
  pmm_free(page);
  assert_false(pmm_is_shared(page));
  assert_int_equal(free_pages, before);
  pmm_free(page);
  assert_int_equal(free_pages, before + 1);
}

/* pmm_alloc_pages: not enough consecutive pages -> returns 0 */
static void test_pmm_alloc_pages_not_enough_consecutive(void **state)
{
  (void)state;
  struct limine_memmap_entry e1 = {
      .base   = 0x100000,
      .length = PAGE_SIZE * 20,
      .type   = LIMINE_MEMMAP_USABLE
  };
  struct limine_memmap_entry   *entries[] = {&e1};
  struct limine_memmap_response memmap = {.entry_count = 1, .entries = entries};
  u64                           hhdm_offset = (u64)fake_hhdm - 0x100000;
  pmm_init(&memmap, hhdm_offset);
  /* Free every other page: 10 are free, never two in a row */
  void *pages[20];
  for(int i = 0; i < 20; i++)
    pages[i] = pmm_alloc();
  for(int i = 0; i < 20; i += 2)
    pmm_free(pages[i]);
  void *r = pmm_alloc_pages(3);
  assert_null(r);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup_teardown(
          test_pmm_init_success, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(test_pmm_free, setup_empty, teardown),
      cmocka_unit_test_setup_teardown(
          test_pmm_alloc_pages, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_pmm_init_no_usable, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_pmm_get_total, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_pmm_alloc_exhausts_then_fails, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(test_pmm_alloc_reuses_low_pages, setup_empty, teardown),
      cmocka_unit_test_setup_teardown(test_pmm_shared_page_waits_for_its_last_owner, setup_empty, teardown),
      cmocka_unit_test_setup_teardown(
          test_pmm_alloc_pages_not_enough_consecutive, setup_empty, teardown
      ),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
