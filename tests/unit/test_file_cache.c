#include "test_common.h"
#include <alcor2/errno.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <stdlib.h>
#include <string.h>

#define TEST_FILE_SIZE (64 * 1024)

static u8   g_file_data[TEST_FILE_SIZE];
static u32  g_read_calls;
static int  pages_left = -1;
static bool invalidate_on_read;

void       *kmalloc(u64 size)
{
  return malloc((size_t)size);
}
void kfree(void *ptr)
{
  free(ptr);
}
void kzero(void *dst, u64 size)
{
  memset(dst, 0, (size_t)size);
}
void *kmemcpy(void *dst, const void *src, u64 size)
{
  return memcpy(dst, src, (size_t)size);
}
void *pmm_alloc(void)
{
  if(pages_left == 0)
    return NULL;
  if(pages_left > 0)
    pages_left--;
  return malloc(PAGE_SIZE);
}
void pmm_free(void *page)
{
  free(page);
}
static void *mapped_page; /* by a process */
bool         pmm_is_shared(const void *page)
{
  return page == mapped_page;
}
u64 vmm_get_hhdm(void)
{
  return 0;
}

i64 vfs_file_ref_read_at(
    const vfs_file_ref_t *file, void *buffer, u64 count, u64 offset
)
{
  (void)file;
  g_read_calls++;
  if(invalidate_on_read)
    file_cache_invalidate(7, 11);
  if(offset >= TEST_FILE_SIZE)
    return 0;
  u64 available = TEST_FILE_SIZE - offset;
  if(count > available)
    count = available;
  memcpy(buffer, g_file_data + offset, (size_t)count);
  return (i64)count;
}

static void test_read_ahead_hits_and_invalidation(void **state)
{
  (void)state;
  for(u32 i = 0; i < TEST_FILE_SIZE; i++)
    g_file_data[i] = (u8)(i ^ 0xA5);

  u64 first_page = 0;
  assert_int_equal(
      file_cache_get_page(
          (vfs_file_ref_t *)1, 7, 11, 0, TEST_FILE_SIZE, &first_page
      ),
      0
  );
  assert_int_equal(g_read_calls, 1);
  assert_memory_equal((void *)first_page, g_file_data, PAGE_SIZE);

  u64 next_page = 0;
  assert_int_equal(
      file_cache_get_page(
          (vfs_file_ref_t *)1, 7, 11, PAGE_SIZE, TEST_FILE_SIZE, &next_page
      ),
      0
  );
  assert_int_equal(g_read_calls, 1);
  assert_memory_equal((void *)next_page, g_file_data + PAGE_SIZE, PAGE_SIZE);

  g_file_data[0] = 0x5A;
  file_cache_invalidate(7, 11);
  assert_int_equal(
      file_cache_get_page(
          (vfs_file_ref_t *)1, 7, 11, 0, TEST_FILE_SIZE, &first_page
      ),
      0
  );
  assert_int_equal(g_read_calls, 2);
  assert_int_equal(((u8 *)first_page)[0], 0x5A);
  file_cache_invalidate(7, 11);
}

static void test_faulting_page_has_priority(void **state)
{
  (void)state;
  u64 phys;
  pages_left             = 1;
  g_file_data[PAGE_SIZE] = 42;
  assert_int_equal(
      file_cache_get_page(
          (vfs_file_ref_t *)1, 7, 11, PAGE_SIZE, PAGE_SIZE + 1, &phys
      ),
      0
  );
  assert_int_equal(((u8 *)phys)[0], 42);
  assert_int_equal(((u8 *)phys)[1], 0);
  assert_int_equal(((u8 *)phys)[PAGE_SIZE - 1], 0);
  pages_left = -1;
  file_cache_invalidate(7, 11);
}

static void test_invalidate_during_read(void **state)
{
  (void)state;
  u64 phys;
  invalidate_on_read = true;
  assert_int_equal(
      file_cache_get_page((vfs_file_ref_t *)1, 7, 11, 0, PAGE_SIZE, &phys),
      -EAGAIN
  );
  invalidate_on_read = false;
  g_file_data[0]     = 123;
  assert_int_equal(
      file_cache_get_page((vfs_file_ref_t *)1, 7, 11, 0, PAGE_SIZE, &phys), 0
  );
  assert_int_equal(((u8 *)phys)[0], 123);
  file_cache_invalidate(7, 11);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test(test_read_ahead_hits_and_invalidation),
      cmocka_unit_test(test_faulting_page_has_priority),
      cmocka_unit_test(test_invalidate_during_read),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
