/* Unit tests for heap allocator (heap.c) */

#include "test_common.h"
#include <alcor2/drivers/console.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Mock PMM and VMM */
static bool pmm_fail = false;

bool        vmm_map_range_alloc(u64 virt_start, u64 count, u64 flags)
{
  (void)virt_start;
  (void)count;
  (void)flags;
  return !pmm_fail;
}

void console_print(const char *msg)
{
  (void)msg;
}

void console_printf(const char *fmt, ...)
{
  (void)fmt;
}

/* Include source for testing statics */
#include "../../src/mm/heap.c"

static void *fake_heap_memory = NULL;

static int   setup_empty(void **state)
{
  (void)state;
  if(fake_heap_memory)
    free(fake_heap_memory);
  fake_heap_memory = malloc(1024 * 1024 * 32); // 32MB
  memset(fake_heap_memory, 0, 1024 * 1024 * 32);

  heap_start   = NULL;
  heap_end     = NULL;
  free_blocks  = NULL;
  heap_size    = 0;
  heap_used    = 0;
  heap_next_va = (u64)fake_heap_memory;
  return 0;
}

static int teardown(void **state)
{
  (void)state;
  if(fake_heap_memory) {
    free(fake_heap_memory);
    fake_heap_memory = NULL;
  }
  return 0;
}

static void test_kmalloc_basic(void **state)
{
  (void)state;

  void *ptr = kmalloc(128);
  assert_non_null(ptr);

  void *ptr2 = kmalloc(64);
  assert_non_null(ptr2);

  // Check block header
  heap_block_t *block1 = (heap_block_t *)((u8 *)ptr - HEAP_HEADER_SIZE);
  assert_int_equal(block1->size, 128);
  assert_false(block1->free);

  kfree(ptr);
  assert_true(block1->free);

  kfree(ptr2);
}

static void test_krealloc_shrink(void **state)
{
  (void)state;
  void *ptr = kmalloc(256);
  assert_non_null(ptr);

  // Write something in the buffer
  memset(ptr, 'A', 256);

  // Reallocate to a smaller size
  void *new_ptr = krealloc(ptr, 128);
  assert_non_null(new_ptr);

  // Check if the contents are preserved
  for(int i = 0; i < 128; i++) {
    assert_int_equal(((u8 *)new_ptr)[i], 'A');
  }

  kfree(new_ptr);
}

static void test_kzalloc(void **state)
{
  (void)state;
  void *ptr = kzalloc(128);
  assert_non_null(ptr);

  // Check if the contents are zeroed
  for(int i = 0; i < 128; i++) {
    assert_int_equal(((u8 *)ptr)[i], 0);
  }
  kfree(ptr);
}

static void test_krealloc_grow(void **state)
{
  (void)state;
  void *ptr = kmalloc(64);
  assert_non_null(ptr);
  memset(ptr, 'B', 64);

  // Grow to a larger size
  void *new_ptr = krealloc(ptr, 512);
  assert_non_null(new_ptr);

  for(int i = 0; i < 64; i++) {
    assert_int_equal(((u8 *)new_ptr)[i], 'B');
  }
  kfree(new_ptr);
}

static void test_heap_split_block(void **state)
{
  (void)state;
  void *ptr1 = kmalloc(1024);
  assert_non_null(ptr1);

  heap_block_t *block1 = (heap_block_t *)((u8 *)ptr1 - HEAP_HEADER_SIZE);

  // Allocate a small chunk. The large free chunk after block1 should be split.
  void *ptr2 = kmalloc(32);
  assert_non_null(ptr2);
  heap_block_t *block2 = (heap_block_t *)((u8 *)ptr2 - HEAP_HEADER_SIZE);

  assert_true(block1->next == block2);
  assert_int_equal(block2->size, 32);

  kfree(ptr1);
  kfree(ptr2);
}

static void test_heap_merge_free_blocks(void **state)
{
  (void)state;
  void *ptr1 = kmalloc(128);
  void *ptr2 = kmalloc(128);
  void *ptr3 = kmalloc(128);
  void *ptr4 =
      kmalloc(128); // Barrier to prevent merging with the rest of the heap

  heap_block_t *b1 = (heap_block_t *)((u8 *)ptr1 - HEAP_HEADER_SIZE);
  heap_block_t *b2 = (heap_block_t *)((u8 *)ptr2 - HEAP_HEADER_SIZE);
  heap_block_t *b3 = (heap_block_t *)((u8 *)ptr3 - HEAP_HEADER_SIZE);

  kfree(ptr1);
  kfree(ptr3);

  // At this point b1 and b3 are free, but b2 is allocated, so they don't merge
  assert_true(b1->free);
  assert_true(b3->free);
  assert_false(b2->free);

  // Now free ptr2. They should all merge into b1
  kfree(ptr2);

  assert_true(b1->free);
  assert_int_equal(b1->size, 3 * 128 + 2 * HEAP_HEADER_SIZE);
  assert_true(b1->next == (heap_block_t *)((u8 *)ptr4 - HEAP_HEADER_SIZE));

  kfree(ptr4);
}

/* The search of a block only sees the free ones */
static void test_free_list_follows_the_blocks(void **state)
{
  (void)state;
  void *p[4];
  for(int i = 0; i < 4; i++)
    p[i] = kmalloc(1000);
  kfree(p[0]);
  kfree(p[2]);
  assert_ptr_equal(kmalloc(1000), p[2]);
  kfree(p[1]); /* merged with p[0] */
  assert_ptr_equal(kmalloc(2000), p[0]);
  kfree(p[3]);
  kfree(p[2]);
  kfree(p[0]);
  assert_ptr_equal(free_blocks, heap_start);
  assert_null(free_links(free_blocks)->next);
  assert_null(heap_start->next);
  assert_int_equal(heap_used, 0);
}

static void test_kmalloc_refuses_huge_sizes(void **state)
{
  (void)state;
  assert_null(kmalloc((u64)-1));
  assert_null(kmalloc(HEAP_MAX_ALLOC + 1));
}

static void test_heap_expand_pmm_fail(void **state)
{
  (void)state;
  pmm_fail = true;
  int rc   = heap_expand(1);
  assert_int_equal(rc, -1);
  pmm_fail = false;
}

static void test_heap_expand_twice_links_blocks(void **state)
{
  (void)state;
  /* Second expand appends a new block - exercises heap_end->next = block */
  heap_expand(1);
  heap_block_t *first = heap_start;
  heap_expand(1);
  assert_non_null(first->next);
}

static void test_kfree_null_is_noop(void **state)
{
  (void)state;
  heap_expand(1);
  u64 used = heap_used;
  kfree(NULL);
  assert_int_equal(heap_used, used);
}

static void test_kfree_bad_magic_is_noop(void **state)
{
  (void)state;
  heap_expand(1);
  static heap_block_t fake = {0};
  fake.magic               = 0xDEAD;
  u64 used                 = heap_used;
  kfree((void *)((u8 *)&fake + HEAP_HEADER_SIZE));
  assert_int_equal(fake.free, 0);
  assert_int_equal(heap_used, used);
}

/* The rest of a split block is linked between its two neighbours */
static void test_split_block_updates_next_prev(void **state)
{
  (void)state;
  heap_expand(2);
  void *p1 = kmalloc(1024);
  void *p2 = kmalloc(32);
  kfree(p1);
  void *p3 = kmalloc(32);
  assert_ptr_equal(p3, p1);

  heap_block_t *used = (heap_block_t *)((u8 *)p3 - HEAP_HEADER_SIZE);
  heap_block_t *next = (heap_block_t *)((u8 *)p2 - HEAP_HEADER_SIZE);
  heap_block_t *rest = used->next;
  assert_true(rest->free);
  assert_ptr_equal(rest->prev, used);
  assert_ptr_equal(rest->next, next);
  assert_ptr_equal(next->prev, rest);
}

static void test_heap_init_pmm_fail(void **state)
{
  (void)state;
  pmm_fail = true;
  heap_init();
  assert_null(heap_start);
  assert_int_equal(heap_size, 0);
  assert_null(kmalloc(16));
  pmm_fail = false;
}

/* heap_init: success path hits console_printf */
static void test_heap_init_success(void **state)
{
  (void)state;
  heap_init(); /* should succeed and call console_printf */
  assert_non_null(heap_start);
}

/* kmalloc(0) -> NULL */
static void test_kmalloc_zero_returns_null(void **state)
{
  (void)state;
  heap_expand(1);
  assert_null(kmalloc(0));
}

static void test_kfree_double_free(void **state)
{
  (void)state;
  heap_expand(1);
  void         *p     = kmalloc(32);
  heap_block_t *block = (heap_block_t *)((u8 *)p - HEAP_HEADER_SIZE);
  kfree(p);
  u64 size = block->size;
  kfree(p);
  assert_true(block->free);
  assert_int_equal(block->size, size);
}

/* krealloc: ptr == NULL -> kmalloc */
static void test_krealloc_null_ptr_acts_as_malloc(void **state)
{
  (void)state;
  heap_expand(1);
  void *p = krealloc(NULL, 32);
  assert_non_null(p);
  kfree(p);
}

/* krealloc: new_size == 0 -> kfree + NULL */
static void test_krealloc_zero_size_acts_as_free(void **state)
{
  (void)state;
  heap_expand(1);
  void *p = kmalloc(32);
  void *r = krealloc(p, 0);
  assert_null(r);
}

static void test_kmalloc_expand_fails_null(void **state)
{
  (void)state;
  pmm_fail = true;
  assert_null(kmalloc(32));
  pmm_fail = false;
}

/* The old block survives a krealloc that fails */
static void test_krealloc_kmalloc_fails_null(void **state)
{
  (void)state;
  heap_expand(1);
  char *p = kmalloc(32);
  memset(p, 'A', 32);
  pmm_fail = true;
  assert_null(krealloc(p, 4096));
  pmm_fail = false;
  for(int i = 0; i < 32; i++)
    assert_int_equal(p[i], 'A');
  kfree(p);
}

static void test_krealloc_bad_magic_null(void **state)
{
  (void)state;
  heap_expand(1);
  char buf[64];
  ((heap_block_t *)(buf))->magic = 0xDEAD0000; /* corrupted magic */
  void *r                        = krealloc(buf + HEAP_HEADER_SIZE, 128);
  assert_null(r);
}

static void test_split_block_next_prev_updated(void **state)
{
  (void)state;
  heap_expand(2);
  /* block->size=160 bytes, size=16: remaining=144 > 64 -> split happens with
   * block->next!=NULL */
  void *p1 = kmalloc(160);
  void *p2 = kmalloc(32);
  kfree(p1);
  void         *p4   = kmalloc(16);
  heap_block_t *b4   = (heap_block_t *)((u8 *)p4 - HEAP_HEADER_SIZE);
  heap_block_t *bnxt = b4->next;
  assert_non_null(bnxt);
  assert_ptr_equal(bnxt->prev, b4);
  kfree(p2);
  kfree(p4);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup_teardown(
          test_kmalloc_basic, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_krealloc_shrink, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(test_kzalloc, setup_empty, teardown),
      cmocka_unit_test_setup_teardown(
          test_krealloc_grow, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_split_block, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_merge_free_blocks, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(test_free_list_follows_the_blocks, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(test_kmalloc_refuses_huge_sizes, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_expand_pmm_fail, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_expand_twice_links_blocks, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_kfree_null_is_noop, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_kfree_bad_magic_is_noop, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_split_block_updates_next_prev, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_init_pmm_fail, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_heap_init_success, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_kmalloc_zero_returns_null, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_kfree_double_free, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_krealloc_null_ptr_acts_as_malloc, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_krealloc_zero_size_acts_as_free, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_split_block_next_prev_updated, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_krealloc_bad_magic_null, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_kmalloc_expand_fails_null, setup_empty, teardown
      ),
      cmocka_unit_test_setup_teardown(
          test_krealloc_kmalloc_fails_null, setup_empty, teardown
      ),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
