/* Block cache over a disk in memory, compared with a plain copy of the data. */

#include "test_common.h"
#include <alcor2/drivers/console.h>

#include <alcor2/errno.h>
#include <alcor2/fs/block_cache.h>
#include <alcor2/proc/sched.h>
#include <alcor2/types.h>
#include <stdlib.h>
#include <string.h>

#define DISK_BLOCKS  600u
#define DISK_SECTORS (DISK_BLOCKS * 8u + 3u) /* the last block is not full */
#define CACHE_BLOCKS 64u

static u8   g_disk[DISK_SECTORS * 512];
static u8   g_model[DISK_SECTORS * 512];
static u8   g_buf[DISK_SECTORS * 512];
static u64  g_memory = CACHE_BLOCKS * 8 * 4096ull;
static int  g_reads, g_writes;
static bool g_fail;
static void (*g_during_read)(void);

void        cpu_disable_interrupts(void) {}
void        cpu_enable_interrupts(void) {}
void        proc_wakeup(const void *channel)
{
  (void)channel;
}

i64 proc_sleep(const void *channel, u64 deadline)
{
  (void)channel;
  (void)deadline;
  fail_msg("nothing else runs in this test");
  return 0;
}

proc_t *proc_current(void)
{
  return NULL;
}

bool proc_kernel_thread(const char *name, void (*body)(void))
{
  (void)name;
  (void)body;
  return true;
}

u64 pit_get_ns(void)
{
  return 0;
}

void console_printf(const char *fmt, ...)
{
  (void)fmt;
}

void *kmemcpy(void *dst, const void *src, u64 n)
{
  return memcpy(dst, src, n);
}

u64 vmm_get_hhdm(void)
{
  return 0;
}

void *pmm_alloc(void)
{
  return aligned_alloc(4096, 4096);
}

u64 pmm_get_total(void)
{
  return g_memory;
}

static i64 disk_read(void *ctx, u64 lba, u32 count, void *buf)
{
  (void)ctx;
  assert_true(lba + count <= DISK_SECTORS);
  g_reads++;
  if(g_fail)
    return -EIO;
  memcpy(buf, g_disk + lba * 512, (size_t)count * 512);
  if(g_during_read) {
    void (*action)(void) = g_during_read;
    g_during_read        = NULL;
    action();
  }
  return 0;
}

static i64 disk_write(void *ctx, u64 lba, u32 count, const void *buf)
{
  (void)ctx;
  assert_true(lba + count <= DISK_SECTORS);
  g_writes++;
  if(g_fail)
    return -EIO;
  memcpy(g_disk + lba * 512, buf, (size_t)count * 512);
  return 0;
}

#include "../../src/fs/block_cache.c"

static const blockdev_t *g_dev;

static int               setup(void **state)
{
  (void)state;
  static const blockdev_t device = {
      .read = disk_read, .write = disk_write, .sectors = DISK_SECTORS
  };
  for(u32 i = 0; i < block_count; i++)
    free(blocks[i].data);
  memset(blocks, 0, sizeof(blocks));
  memset(hash, 0, sizeof(hash));
  block_count = dirty_count = 0;
  newest = oldest = NULL;
  for(size_t i = 0; i < sizeof(g_disk); i++)
    g_disk[i] = (u8)rand();
  memcpy(g_model, g_disk, sizeof(g_disk));
  g_reads = g_writes = 0;
  g_fail             = false;
  g_during_read      = NULL;
  g_dev              = block_cache_init(&device);
  return 0;
}

static void expect_read(u64 lba, u32 count)
{
  assert_int_equal(g_dev->read(NULL, lba, count, g_buf), 0);
  assert_memory_equal(g_buf, g_model + lba * 512, count * 512);
}

static void write_random(u64 lba, u32 count)
{
  for(u32 i = 0; i < count * 512; i++)
    g_model[lba * 512 + i] = (u8)rand();
  assert_int_equal(g_dev->write(NULL, lba, count, g_model + lba * 512), 0);
}

static void random_accesses(void **state)
{
  (void)state;
  srand(42);
  for(int i = 0; i < 20000; i++) {
    u32 count = 1 + (u32)rand() % (i % 50 ? 20 : 200);
    u64 lba   = (u64)rand() % (DISK_SECTORS - count + 1);
    if(rand() % 2)
      write_random(lba, count);
    else
      expect_read(lba, count);
    if(i % 1000 == 0) {
      assert_int_equal(block_cache_flush(), 0);
      assert_memory_equal(g_disk, g_model, sizeof(g_disk));
    }
  }
  assert_int_equal(block_count, CACHE_BLOCKS);
}

static void second_read_is_free(void **state)
{
  (void)state;
  expect_read(80, 8);
  g_reads = 0;
  expect_read(80, 8);
  expect_read(83, 2);
  assert_int_equal(g_reads, 0);
}

static void sequential_reads_are_grouped(void **state)
{
  (void)state;
  for(u32 i = 0; i < 48; i++)
    expect_read(i * 8, 8);
  assert_true(g_reads <= 4);
}

static void writes_are_delayed_and_grouped(void **state)
{
  (void)state;
  for(u32 i = 0; i < 16; i++)
    write_random((15 - i) * 8, 8);
  write_random(3, 1);
  assert_int_equal(g_reads + g_writes, 0);
  assert_int_equal(block_cache_flush(), 0);
  assert_int_equal(g_writes, 1);
  assert_memory_equal(g_disk, g_model, sizeof(g_disk));
  assert_int_equal(block_cache_flush(), 0);
  assert_int_equal(g_writes, 1);
}

static void errors_lose_nothing(void **state)
{
  (void)state;
  g_fail = true;
  assert_int_equal(g_dev->read(NULL, 0, 8, g_buf), -EIO);
  write_random(16, 24);
  assert_int_equal(block_cache_flush(), -EIO);
  g_fail = false;
  expect_read(0, 8);
  assert_int_equal(block_cache_flush(), 0);
  assert_memory_equal(g_disk, g_model, sizeof(g_disk));
}

static void outside_of_the_disk(void **state)
{
  (void)state;
  assert_int_equal(g_dev->read(NULL, DISK_SECTORS, 1, g_buf), -EINVAL);
  assert_int_equal(g_dev->read(NULL, DISK_SECTORS - 1, 2, g_buf), -EINVAL);
  assert_int_equal(g_dev->write(NULL, DISK_SECTORS, 1, g_buf), -EINVAL);
  expect_read(DISK_SECTORS - 1, 1);
  write_random(DISK_SECTORS - 2, 2);
  assert_int_equal(block_cache_flush(), 0);
  assert_memory_equal(g_disk, g_model, sizeof(g_disk));
}

/* Another process writes a block, which then leaves the cache, all while its
 * old content is being read. */
static void write_and_forget(void)
{
  write_random(800, 8);
  assert_int_equal(block_cache_flush(), 0);
  block_t *b = find(100);
  while(oldest != b) {
    block_t *first = oldest;
    unlink_age(first);
    link_newest(first);
  }
  assert_ptr_equal(take_block(), b);
  link_newest(b);
  b->number    = DISK_BLOCKS + 1000; /* a block that nobody asks for */
  b->hash_next = hash[b->number % HASH_SIZE];
  hash[b->number % HASH_SIZE] = b;
}

static void stale_reads_are_dropped(void **state)
{
  (void)state;
  for(u32 i = 0; i < CACHE_BLOCKS; i++)
    expect_read(i * 8, 8);
  g_during_read = write_and_forget;
  expect_read(800, 8);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(random_accesses, setup),
      cmocka_unit_test_setup(second_read_is_free, setup),
      cmocka_unit_test_setup(sequential_reads_are_grouped, setup),
      cmocka_unit_test_setup(writes_are_delayed_and_grouped, setup),
      cmocka_unit_test_setup(errors_lose_nothing, setup),
      cmocka_unit_test_setup(outside_of_the_disk, setup),
      cmocka_unit_test_setup(stale_reads_are_dropped, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
