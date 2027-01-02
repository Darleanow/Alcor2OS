/**
 * @file src/fs/file_cache.c
 * @brief Bounded read-ahead cache for file-backed executable pages.
 */

#include <alcor2/errno.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>

#define FILE_CACHE_PAGE_COUNT 4096
#define FILE_CACHE_BUCKETS    8192
#define FILE_CACHE_READAHEAD  (16ULL * PAGE_SIZE)
#define REVISION_BUCKETS      1024

typedef struct cache_entry
{
  u64                 mount_id;
  u64                 ino;
  u64                 offset;
  u64                 phys;
  u64                 last_used;
  struct cache_entry *next;
} cache_entry_t;

static cache_entry_t  entries[FILE_CACHE_PAGE_COUNT];
static cache_entry_t *buckets[FILE_CACHE_BUCKETS];
static cache_entry_t *free_list;
static u32            used_slots;
static u64            cache_clock;

/* A write during a blocking read must discard the stale read-ahead window.
 * Hash collisions only cause an extra read. */
static u64 revisions[REVISION_BUCKETS];

/* Pages of the files of each bucket: most of the files written have none. */
static u32 cached_pages[REVISION_BUCKETS];

static u32 file_hash(u64 mount_id, u64 ino)
{
  return (u32)((mount_id * 2654435761u) ^ ino ^ (ino >> 32));
}

static u32 file_bucket(u64 mount_id, u64 ino)
{
  return file_hash(mount_id, ino) % REVISION_BUCKETS;
}

static cache_entry_t **bucket_for(u64 mount_id, u64 ino, u64 offset)
{
  u64 key = file_hash(mount_id, ino) + offset / PAGE_SIZE;
  return &buckets[key % FILE_CACHE_BUCKETS];
}

static cache_entry_t *find_page(u64 mount_id, u64 ino, u64 offset)
{
  cache_entry_t *entry = *bucket_for(mount_id, ino, offset);
  for(; entry; entry = entry->next) {
    if(entry->mount_id == mount_id && entry->ino == ino &&
       entry->offset == offset)
      return entry;
  }
  return NULL;
}

static void unlink_page(cache_entry_t *entry)
{
  cache_entry_t **link = bucket_for(entry->mount_id, entry->ino, entry->offset);
  while(*link != entry)
    link = &(*link)->next;
  *link = entry->next;
  cached_pages[file_bucket(entry->mount_id, entry->ino)]--;
}

static cache_entry_t *reserve_page(void)
{
  if(!free_list && used_slots == FILE_CACHE_PAGE_COUNT) {
    /* Reuse the oldest page even if the physical allocator is exhausted. */
    cache_entry_t *oldest = entries;
    for(u32 i = 1; i < used_slots; i++)
      if(entries[i].last_used < oldest->last_used)
        oldest = &entries[i];
    if(pmm_is_shared((void *)oldest->phys)) { /* a process runs it */
      void *page = pmm_alloc();
      if(!page)
        return NULL;
      pmm_free((void *)oldest->phys);
      oldest->phys = (u64)page;
    }
    unlink_page(oldest);
    return oldest;
  }

  void *page = pmm_alloc();
  if(!page)
    return NULL;

  cache_entry_t *entry = free_list;
  if(entry)
    free_list = entry->next;
  else
    entry = &entries[used_slots++];
  entry->phys = (u64)page;
  return entry;
}

static i64 file_cache_read_window(
    const vfs_file_ref_t *file, u64 offset, u64 length, u8 *buffer
)
{
  u64 done = 0;
  while(done < length) {
    i64 n =
        vfs_file_ref_read_at(file, buffer + done, length - done, offset + done);
    if(n <= 0)
      return n < 0 ? n : -EIO;
    done += (u64)n;
  }
  return 0;
}

static cache_entry_t *
    cache_page(u64 mount_id, u64 ino, u64 offset, const u8 *data)
{
  cache_entry_t *entry = find_page(mount_id, ino, offset);
  if(entry)
    return entry;

  entry = reserve_page();
  if(!entry)
    return NULL;

  kmemcpy(phys_to_virt(entry->phys), data, PAGE_SIZE);
  entry->mount_id  = mount_id;
  entry->ino       = ino;
  entry->offset    = offset;
  entry->last_used = ++cache_clock;

  cache_entry_t **bucket = bucket_for(mount_id, ino, offset);
  entry->next            = *bucket;
  *bucket                = entry;
  cached_pages[file_bucket(mount_id, ino)]++;
  return entry;
}

i64 file_cache_get_page(
    const vfs_file_ref_t *file, u64 mount_id, u64 ino, u64 file_offset,
    u64 file_size, u64 *phys
)
{
  if(!file || !phys || (file_offset & (PAGE_SIZE - 1)) != 0 ||
     file_offset >= file_size)
    return -EINVAL;

  cache_entry_t *entry = find_page(mount_id, ino, file_offset);
  if(entry) {
    entry->last_used = ++cache_clock;
    *phys            = entry->phys;
    return 0;
  }

  u64 start  = file_offset & ~(FILE_CACHE_READAHEAD - 1);
  u64 length = file_size - start;
  if(length > FILE_CACHE_READAHEAD)
    length = FILE_CACHE_READAHEAD;

  u64 capacity = (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1ULL);
  u8 *window   = kmalloc(capacity);
  if(!window)
    return -ENOMEM;

  u32 slot     = file_bucket(mount_id, ino);
  u64 revision = revisions[slot];
  i64 rc       = file_cache_read_window(file, start, length, window);
  if(rc < 0)
    goto out;
  if(revision != revisions[slot]) {
    rc = -EAGAIN;
    goto out;
  }
  kzero(window + length, capacity - length);

  /* Cache the faulting page first. Read-ahead is best effort. */
  entry =
      cache_page(mount_id, ino, file_offset, window + (file_offset - start));
  if(!entry) {
    rc = -ENOMEM;
    goto out;
  }
  *phys = entry->phys;
  for(u64 off = 0; off < length; off += PAGE_SIZE) {
    if(start + off != file_offset &&
       !cache_page(mount_id, ino, start + off, window + off))
      break;
  }

out:
  kfree(window);
  return rc;
}

void file_cache_invalidate(u64 mount_id, u64 ino)
{
  u32 bucket = file_bucket(mount_id, ino);
  revisions[bucket]++;
  if(cached_pages[bucket] == 0)
    return;
  for(u32 i = 0; i < used_slots; i++) {
    cache_entry_t *entry = &entries[i];
    if(!entry->phys || entry->mount_id != mount_id || entry->ino != ino)
      continue;
    unlink_page(entry);
    pmm_free((void *)entry->phys);
    entry->phys = 0;
    entry->next = free_list;
    free_list   = entry;
  }
}
