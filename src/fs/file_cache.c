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
#define FILE_CACHE_READAHEAD  (16 * PAGE_SIZE)
#define FILE_STATE_COUNT      1024

typedef struct
{
  u64  mount_id;
  u64  ino;
  u64  file_offset;
  u64  generation;
  u64  phys;
  u64  last_used;
  i32  hash_next;
  i32  free_next;
  bool in_use;
} file_cache_entry_t;

typedef struct
{
  u64  mount_id;
  u64  ino;
  u64  generation;
  u64  last_used;
  bool in_use;
} file_state_t;

static file_cache_entry_t g_entries[FILE_CACHE_PAGE_COUNT];
static i32                g_buckets[FILE_CACHE_BUCKETS];
static file_state_t       g_file_states[FILE_STATE_COUNT];
static u64                g_cache_clock;
static u64                g_state_clock;
static u64                g_next_generation = 1;
static u32                g_next_unused;
static i32                g_free_head;

static u32 file_cache_hash(u64 mount_id, u64 ino, u64 file_offset)
{
  u64 hash = mount_id * 0x9E3779B185EBCA87ULL;
  hash ^= ino + 0xC2B2AE3D27D4EB4FULL + (hash << 6) + (hash >> 2);
  hash ^=
      (file_offset >> 12) + 0x165667B19E3779F9ULL + (hash << 6) + (hash >> 2);
  return (u32)(hash & (FILE_CACHE_BUCKETS - 1));
}

static i32
    file_cache_find(u64 mount_id, u64 ino, u64 file_offset, u64 generation)
{
  u32 bucket = file_cache_hash(mount_id, ino, file_offset);
  for(i32 link = g_buckets[bucket]; link != 0;
      link     = g_entries[link - 1].hash_next) {
    i32                 index = link - 1;
    file_cache_entry_t *entry = &g_entries[index];
    if(entry->mount_id == mount_id && entry->ino == ino &&
       entry->file_offset == file_offset && entry->generation == generation) {
      entry->last_used = ++g_cache_clock;
      return index;
    }
  }
  return -1;
}

static void file_cache_unlink_hash(i32 index)
{
  file_cache_entry_t *entry = &g_entries[index];
  u32 bucket = file_cache_hash(entry->mount_id, entry->ino, entry->file_offset);
  i32 *link  = &g_buckets[bucket];
  while(*link && *link - 1 != index)
    link = &g_entries[*link - 1].hash_next;
  if(*link)
    *link = entry->hash_next;
}

static void file_cache_free_entry(i32 index)
{
  file_cache_entry_t *entry = &g_entries[index];
  if(!entry->in_use)
    return;
  file_cache_unlink_hash(index);
  pmm_free((void *)entry->phys);
  entry->in_use    = false;
  entry->phys      = 0;
  entry->hash_next = 0;
  entry->free_next = g_free_head;
  g_free_head      = index + 1;
}

static void file_cache_return_empty_slot(i32 index)
{
  file_cache_entry_t *entry = &g_entries[index];
  entry->in_use             = false;
  entry->phys               = 0;
  entry->hash_next          = 0;
  entry->free_next          = g_free_head;
  g_free_head               = index + 1;
}

static i32 file_cache_take_slot(void)
{
  if(g_free_head) {
    i32 index                  = g_free_head - 1;
    g_free_head                = g_entries[index].free_next;
    g_entries[index].free_next = 0;
    return index;
  }
  if(g_next_unused < FILE_CACHE_PAGE_COUNT)
    return (i32)g_next_unused++;

  u32 victim = 0;
  for(u32 i = 1; i < FILE_CACHE_PAGE_COUNT; i++) {
    if(g_entries[i].last_used < g_entries[victim].last_used)
      victim = i;
  }
  file_cache_free_entry((i32)victim);
  g_free_head                 = g_entries[victim].free_next;
  g_entries[victim].free_next = 0;
  return (i32)victim;
}

static u64 file_state_generation(u64 mount_id, u64 ino)
{
  file_state_t *free_slot = NULL;
  file_state_t *oldest    = &g_file_states[0];

  for(u32 i = 0; i < FILE_STATE_COUNT; i++) {
    file_state_t *state = &g_file_states[i];
    if(state->in_use && state->mount_id == mount_id && state->ino == ino) {
      state->last_used = ++g_state_clock;
      return state->generation;
    }
    if(!state->in_use && !free_slot)
      free_slot = state;
    if(state->last_used < oldest->last_used)
      oldest = state;
  }

  file_state_t *state = free_slot ? free_slot : oldest;
  state->mount_id     = mount_id;
  state->ino          = ino;
  state->generation   = g_next_generation++;
  if(g_next_generation == 0)
    g_next_generation = 1;
  state->last_used = ++g_state_clock;
  state->in_use    = true;
  return state->generation;
}

static i64 file_cache_read_window(
    vfs_file_ref_t *file, u64 offset, u64 length, u8 *buffer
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

static i64 file_cache_insert(
    u64 mount_id, u64 ino, u64 file_offset, u64 generation, const u8 *data
)
{
  if(file_cache_find(mount_id, ino, file_offset, generation) >= 0)
    return 0;

  i32 index = file_cache_take_slot();
  if(index < 0)
    return -ENOMEM;

  void *page = pmm_alloc();
  if(!page) {
    file_cache_return_empty_slot(index);
    return -ENOMEM;
  }

  kmemcpy(phys_to_virt((u64)page), data, PAGE_SIZE);
  file_cache_entry_t *entry = &g_entries[index];
  entry->mount_id           = mount_id;
  entry->ino                = ino;
  entry->file_offset        = file_offset;
  entry->generation         = generation;
  entry->phys               = (u64)page;
  entry->in_use             = true;
  entry->last_used          = ++g_cache_clock;

  u32 bucket        = file_cache_hash(mount_id, ino, file_offset);
  entry->hash_next  = g_buckets[bucket];
  g_buckets[bucket] = index + 1;
  return 0;
}

i64 file_cache_get_page(
    vfs_file_ref_t *file, u64 mount_id, u64 ino, u64 file_offset, u64 file_size,
    u64 *phys
)
{
  if(!file || !phys || (file_offset & (PAGE_SIZE - 1)) != 0 ||
     file_offset >= file_size)
    return -EINVAL;

  for(int attempt = 0; attempt < 2; attempt++) {
    u64 generation = file_state_generation(mount_id, ino);
    i32 index      = file_cache_find(mount_id, ino, file_offset, generation);
    if(index >= 0) {
      *phys = g_entries[index].phys;
      return 0;
    }

    u64 window_start = file_offset & ~((u64)FILE_CACHE_READAHEAD - 1);
    u64 window_size  = file_size - window_start;
    if(window_size > FILE_CACHE_READAHEAD)
      window_size = FILE_CACHE_READAHEAD;

    u8 *window = kmalloc(FILE_CACHE_READAHEAD);
    if(!window)
      return -ENOMEM;
    kzero(window, FILE_CACHE_READAHEAD);
    i64 read_result =
        file_cache_read_window(file, window_start, window_size, window);
    if(read_result < 0) {
      kfree(window);
      return read_result;
    }

    if(file_state_generation(mount_id, ino) != generation) {
      kfree(window);
      continue;
    }

    i64 insert_error = 0;
    for(u64 off = 0; off < window_size; off += PAGE_SIZE) {
      u64 page_offset = window_start + off;
      i32 cached      = file_cache_find(mount_id, ino, page_offset, generation);
      if(cached >= 0)
        continue;
      i64 insert_result = file_cache_insert(
          mount_id, ino, page_offset, generation, window + off
      );
      if(insert_result < 0)
        insert_error = insert_result;
    }
    kfree(window);

    index = file_cache_find(mount_id, ino, file_offset, generation);
    if(index >= 0) {
      *phys = g_entries[index].phys;
      return 0;
    }
    if(insert_error < 0)
      return insert_error;
  }

  return -EAGAIN;
}

void file_cache_invalidate(u64 mount_id, u64 ino)
{
  for(u32 i = 0; i < FILE_STATE_COUNT; i++) {
    file_state_t *state = &g_file_states[i];
    if(state->in_use && state->mount_id == mount_id && state->ino == ino) {
      state->generation = g_next_generation++;
      if(g_next_generation == 0)
        g_next_generation = 1;
      state->last_used = ++g_state_clock;
      break;
    }
  }

  for(u32 i = 0; i < FILE_CACHE_PAGE_COUNT; i++) {
    if(g_entries[i].in_use && g_entries[i].mount_id == mount_id &&
       g_entries[i].ino == ino)
      file_cache_free_entry((i32)i);
  }
}
