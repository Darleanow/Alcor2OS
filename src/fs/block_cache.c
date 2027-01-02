/**
 * @file src/fs/block_cache.c
 * @brief Disk blocks kept in memory, with delayed writes.
 *
 * Kernel code is not preempted, so the lists only change where a function calls
 * the disk or waits. What was found before such a call is looked up again.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/arch/pit.h>
#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/fs/block_cache.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/sched.h>

#define SECTOR_BYTES  512ull
#define BLOCK_BYTES   4096ull
#define BLOCK_SECTORS 8u
#define MAX_BLOCKS    16384u /* 64 MiB */
#define HASH_SIZE     16384u

/** @brief Blocks moved by one disk command. */
#define RUN_BLOCKS 16u

/** @brief Part of the memory that the cache can take. */
#define MEMORY_SHARE 8u

typedef struct block
{
  u64           number; /**< Position on the disk, in blocks. */
  u8           *data;
  struct block *hash_next;
  struct block *newer;
  struct block *older;
  bool          dirty; /**< Newer than the disk. */
} block_t;

static const blockdev_t *disk;
static block_t           blocks[MAX_BLOCKS];
static block_t          *hash[HASH_SIZE];
static u32               block_count;
static u32               block_limit;
static u32               dirty_count;
static block_t          *newest;
static block_t          *oldest;

/* One disk command of each kind at a time, each with its buffer. */
typedef struct
{
  u8   data[RUN_BLOCKS * BLOCK_BYTES];
  bool busy;
} transfer_t;

static transfer_t reading;
static transfer_t writing;

/* Blocks that are being read, and whether one of them was written meanwhile. */
static u64  reading_first;
static u32  reading_count;
static bool reading_stale;

static void acquire(transfer_t *transfer)
{
  while(transfer->busy)
    proc_sleep(transfer, 0);
  transfer->busy = true;
}

static void release(transfer_t *transfer)
{
  transfer->busy = false;
  proc_wakeup(transfer);
}

static block_t *find(u64 number)
{
  block_t *b = hash[number % HASH_SIZE];
  while(b && b->number != number)
    b = b->hash_next;
  return b;
}

static void unlink_age(block_t *b)
{
  *(b->newer ? &b->newer->older : &newest) = b->older;
  *(b->older ? &b->older->newer : &oldest) = b->newer;
}

static void link_newest(block_t *b)
{
  b->newer = NULL;
  b->older = newest;
  if(newest)
    newest->newer = b;
  else
    oldest = b;
  newest = b;
}

static void set_dirty(block_t *b, bool dirty)
{
  if(b->dirty != dirty)
    dirty_count += dirty ? 1 : (u32)-1;
  b->dirty = dirty;
}

/** @brief Take a new block, or the oldest clean one. NULL if all are dirty. */
static block_t *take_block(void)
{
  if(block_count < block_limit) {
    void *page = pmm_alloc();
    if(page) {
      block_t *b = &blocks[block_count++];
      b->data    = phys_to_virt((u64)page);
      return b;
    }
    block_limit = block_count; /* the memory is full, stay at this size */
  }

  block_t *b = oldest;
  while(b && b->dirty)
    b = b->newer;
  if(!b)
    return NULL;
  block_t **link = &hash[b->number % HASH_SIZE];
  while(*link != b)
    link = &(*link)->hash_next;
  *link = b->hash_next;
  unlink_age(b);
  return b;
}

/** @brief Sectors of a run of blocks, less at the very end of the disk. */
static u32 run_sectors(u64 first, u32 count)
{
  u64 sectors = (u64)count * BLOCK_SECTORS;
  u64 left    = disk->sectors - first * BLOCK_SECTORS;
  return (u32)(sectors < left ? sectors : left);
}

/** @brief Lowest dirty block from @p start on, or from the first one. */
static block_t *next_dirty(u64 start)
{
  block_t *next = NULL, *first = NULL;
  for(u32 i = 0; i < block_count; i++) {
    block_t *b = &blocks[i];
    if(!b->dirty)
      continue;
    if(!first || b->number < first->number)
      first = b;
    if(b->number >= start && (!next || b->number < next->number))
      next = b;
  }
  return next ? next : first;
}

/** @brief Write one run of dirty blocks. */
static i64 write_run(void)
{
  static u64 position; /* sweep the disk in one direction */
  acquire(&writing);
  const block_t *b = next_dirty(position);
  if(!b) {
    release(&writing);
    return 0;
  }

  u64 first = b->number;
  u32 count = 0;
  for(block_t *d = find(first); d && d->dirty && count < RUN_BLOCKS;
      d          = find(first + count)) {
    kmemcpy(writing.data + count * BLOCK_BYTES, d->data, BLOCK_BYTES);
    set_dirty(d, false); /* a write during the command sets it again */
    count++;
  }

  i64 ret = disk->write(
      disk->ctx, first * BLOCK_SECTORS, run_sectors(first, count), writing.data
  );
  position = first + count;
  if(ret < 0) {
    console_printf("[CACHE] Write error at block %u\n", (u32)first);
    for(u32 i = 0; i < count; i++) {
      block_t *d = find(first + i);
      if(d)
        set_dirty(d, true);
    }
  }
  release(&writing);
  return ret < 0 ? ret : 0;
}

/** @brief Find or add a block. A new one has any content. NULL on error. */
static block_t *get_block(u64 number, bool *added)
{
  for(;;) {
    block_t *b = find(number);
    *added     = false;
    if(!b) {
      b = take_block();
      if(!b) {
        if(block_count == 0 || write_run() < 0)
          return NULL;
        continue;
      }
      *added                   = true;
      b->number                = number;
      b->dirty                 = false;
      b->hash_next             = hash[number % HASH_SIZE];
      hash[number % HASH_SIZE] = b;
      link_newest(b);
    }
    return b;
  }
}

/**
 * @brief Read block @p number and some of the next ones.
 *
 * @param wanted  Blocks that the caller needs in a row. More are read when the
 *                previous block is in the cache: the access is sequential.
 */
static i64 load(u64 number, u32 wanted)
{
  acquire(&reading);
  u32 limit = number > 0 && find(number - 1) ? RUN_BLOCKS : wanted;
  if(limit > RUN_BLOCKS)
    limit = RUN_BLOCKS;
  u32 count = 0;
  while(count < limit && !find(number + count) &&
        (number + count) * BLOCK_SECTORS < disk->sectors)
    count++;

  i64 ret = 0;
  if(count > 0) {
    reading_first = number;
    reading_count = count;
    reading_stale = false;
    ret           = disk->read(
        disk->ctx, number * BLOCK_SECTORS, run_sectors(number, count),
        reading.data
    );
    for(u32 i = 0; i < count && ret >= 0 && !reading_stale; i++) {
      bool     added;
      block_t *b = get_block(number + i, &added);
      if(!b)
        ret = -ENOMEM;
      else if(added)
        kmemcpy(b->data, reading.data + i * BLOCK_BYTES, BLOCK_BYTES);
    }
    reading_count = 0;
  }
  release(&reading);
  return ret < 0 ? ret : 0;
}

/** @brief Block @p number with its content, read if needed. */
static i64 get_loaded(u64 number, u32 wanted, block_t **block)
{
  while(!(*block = find(number))) {
    i64 ret = load(number, wanted);
    if(ret < 0)
      return ret;
  }
  unlink_age(*block);
  link_newest(*block);
  return 0;
}

static bool valid_range(u64 lba, u32 count)
{
  return lba < disk->sectors && count <= disk->sectors - lba;
}

static i64 cache_read(void *ctx, u64 lba, u32 count, void *buf)
{
  (void)ctx;
  if(!valid_range(lba, count))
    return -EINVAL;
  u8 *dst = buf;
  while(count > 0) {
    u32 offset  = (u32)(lba % BLOCK_SECTORS);
    u32 sectors = BLOCK_SECTORS - offset;
    if(sectors > count)
      sectors = count;
    block_t *b;
    i64      ret = get_loaded(
        lba / BLOCK_SECTORS,
        (offset + count + BLOCK_SECTORS - 1) / BLOCK_SECTORS, &b
    );
    if(ret < 0)
      return ret;
    kmemcpy(dst, b->data + offset * SECTOR_BYTES, sectors * SECTOR_BYTES);
    dst += sectors * SECTOR_BYTES;
    lba += sectors;
    count -= sectors;
  }
  return 0;
}

static void writer(void);

static i64  cache_write(void *ctx, u64 lba, u32 count, const void *buf)
{
  (void)ctx;
  if(!valid_range(lba, count))
    return -EINVAL;
  static bool writer_started; /* not at boot: the shell must be process 1 */
  if(!writer_started && proc_current())
    writer_started = proc_kernel_thread("disk writer", writer);

  const u8 *src = buf;
  while(count > 0) {
    u64 number  = lba / BLOCK_SECTORS;
    u32 offset  = (u32)(lba % BLOCK_SECTORS);
    u32 sectors = BLOCK_SECTORS - offset;
    if(sectors > count)
      sectors = count;

    /* Do not let the dirty blocks fill the cache. */
    while(dirty_count > block_limit / 2)
      if(write_run() < 0)
        return -EIO;

    block_t *b;
    bool     added;
    if(sectors == BLOCK_SECTORS) {
      b = get_block(number, &added);
      if(!b)
        return -EIO;
    } else {
      i64 ret = get_loaded(number, 1, &b);
      if(ret < 0)
        return ret;
    }
    kmemcpy(b->data + offset * SECTOR_BYTES, src, sectors * SECTOR_BYTES);
    set_dirty(b, true);
    if(number - reading_first < reading_count)
      reading_stale = true;
    src += sectors * SECTOR_BYTES;
    lba += sectors;
    count -= sectors;
  }
  return 0;
}

const blockdev_t *block_cache_init(const blockdev_t *device)
{
  static blockdev_t cached = {.read = cache_read, .write = cache_write};
  disk                     = device;
  cached.sectors           = device->sectors;
  u64 share                = pmm_get_total() / PAGE_SIZE / MEMORY_SHARE;
  block_limit              = share < MAX_BLOCKS ? (u32)share : MAX_BLOCKS;
  return &cached;
}

i64 block_cache_flush(void)
{
  i64 ret = 0;
  while(dirty_count > 0 && ret == 0)
    ret = write_run();
  acquire(&writing); /* another process can still be writing */
  release(&writing);
  return ret;
}

/** @brief Body of the kernel thread that writes the delayed blocks. */
static void writer(void)
{
  for(;;) {
    cpu_disable_interrupts();
    proc_sleep(&disk, pit_get_ns() + BLOCK_CACHE_DELAY_MS * 1000000ull);
    cpu_enable_interrupts();
    (void)block_cache_flush();
  }
}
