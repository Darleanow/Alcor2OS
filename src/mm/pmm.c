/**
 * @file src/mm/pmm.c
 * @brief Physical memory manager using a bitmap.
 */

#include <alcor2/kstdlib.h>
#include <alcor2/limine.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/types.h>

#define BITS_PER_ENTRY 64

static u64 *bitmap;       /**< One bit per page, set when it is used. */
static u8  *extra_owners; /**< Owners of each page after the first one. */
static u64  bitmap_size;
static u64  total_pages;
static u64  free_pages;
static u64  first_free; /**< The bitmap has no free page before this entry. */

static inline void bitmap_set(u64 page)
{
  bitmap[page / BITS_PER_ENTRY] |= 1ULL << (page % BITS_PER_ENTRY);
}

static inline void bitmap_clear(u64 page)
{
  bitmap[page / BITS_PER_ENTRY] &= ~(1ULL << (page % BITS_PER_ENTRY));
}

static inline bool bitmap_test(u64 page)
{
  return bitmap[page / BITS_PER_ENTRY] & (1ULL << (page % BITS_PER_ENTRY));
}

void pmm_init(struct limine_memmap_response *memmap, u64 hhdm_offset)
{
  /* The reserved regions above the memory are not counted. */
  u64 highest_addr = 0;
  for(u64 i = 0; i < memmap->entry_count; i++) {
    const struct limine_memmap_entry *e   = memmap->entries[i];
    u64                               top = e->base + e->length;
    if(e->type == LIMINE_MEMMAP_USABLE && top > highest_addr)
      highest_addr = top;
  }

  bitmap      = NULL;
  free_pages  = 0;
  first_free  = 0;
  total_pages = highest_addr / PAGE_SIZE;
  bitmap_size =
      (total_pages + BITS_PER_ENTRY - 1) / BITS_PER_ENTRY * sizeof(u64);

  u64 tables_size = bitmap_size + total_pages;
  for(u64 i = 0; i < memmap->entry_count; i++) {
    struct limine_memmap_entry *e = memmap->entries[i];
    if(e->type == LIMINE_MEMMAP_USABLE && e->length >= tables_size) {
      bitmap       = (u64 *)(e->base + hhdm_offset);
      extra_owners = (u8 *)bitmap + bitmap_size;
      e->base += tables_size;
      e->length -= tables_size;
      break;
    }
  }
  if(!bitmap)
    return;

  kmemset(bitmap, 0xFF, bitmap_size);
  kzero(extra_owners, total_pages);

  for(u64 i = 0; i < memmap->entry_count; i++) {
    const struct limine_memmap_entry *e = memmap->entries[i];
    if(e->type == LIMINE_MEMMAP_USABLE) {
      u64 start = (e->base + PAGE_SIZE - 1) / PAGE_SIZE;
      u64 end   = (e->base + e->length) / PAGE_SIZE;
      for(u64 p = start; p < end; p++) {
        bitmap_clear(p);
        free_pages++;
      }
    }
  }
}

void *pmm_alloc(void)
{
  if(free_pages == 0)
    return NULL;
  while(bitmap[first_free] == ALL_BITS_SET)
    first_free++;

  u64 page =
      first_free * BITS_PER_ENTRY + (u64)__builtin_ctzll(~bitmap[first_free]);
  bitmap_set(page);
  free_pages--;
  return (void *)(page * PAGE_SIZE);
}

void *pmm_alloc_pages(u64 count)
{
  if(count == 0 || free_pages < count)
    return NULL;

  u64 found = 0;
  for(u64 page = first_free * BITS_PER_ENTRY; page < total_pages; page++) {
    found = bitmap_test(page) ? 0 : found + 1;
    if(found == count) {
      u64 start = page + 1 - count;
      for(u64 i = start; i <= page; i++)
        bitmap_set(i);
      free_pages -= count;
      return (void *)(start * PAGE_SIZE);
    }
  }
  return NULL;
}

void pmm_free(void *addr)
{
  u64 page = (u64)addr / PAGE_SIZE;
  if(page >= total_pages || !bitmap_test(page))
    return;
  if(extra_owners[page] > 0) {
    extra_owners[page]--;
    return;
  }
  bitmap_clear(page);
  free_pages++;
  if(page / BITS_PER_ENTRY < first_free)
    first_free = page / BITS_PER_ENTRY;
}

void pmm_free_pages(void *addr, usize count)
{
  for(usize i = 0; i < count; i++)
    pmm_free((u8 *)addr + i * PAGE_SIZE);
}

void pmm_share(void *addr)
{
  extra_owners[(u64)addr / PAGE_SIZE]++;
}

bool pmm_is_shared(const void *addr)
{
  return extra_owners[(u64)addr / PAGE_SIZE] > 0;
}

u64 pmm_get_total(void)
{
  return total_pages * PAGE_SIZE;
}

u64 pmm_get_free(void)
{
  return free_pages * PAGE_SIZE;
}
