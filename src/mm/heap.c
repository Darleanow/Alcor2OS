/**
 * @file src/mm/heap.c
 * @brief Kernel heap allocator implementation.
 *
 * First-fit allocator with block coalescing. All the blocks are in a list
 * ordered by address, the free ones are also in a second list.
 */

#include <alcor2/drivers/console.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>

/** @brief Fewest pages added at once. */
#define HEAP_EXPAND_PAGES 16

/** @brief Largest allocation, so that the size fits in the header. */
#define HEAP_MAX_ALLOC (1ULL << 30)

/** @brief Content of a free block. */
typedef struct
{
  heap_block_t *next;
  heap_block_t *prev;
} free_links_t;

static heap_block_t *heap_start   = NULL;
static heap_block_t *heap_end     = NULL;
static heap_block_t *free_blocks  = NULL;
static u64           heap_size    = 0;
static u64           heap_used    = 0;
static u64           heap_next_va = KERNEL_HEAP_BASE;

static free_links_t *free_links(heap_block_t *block)
{
  return (free_links_t *)((u8 *)block + HEAP_HEADER_SIZE);
}

static void add_free(heap_block_t *block)
{
  *free_links(block) = (free_links_t) {.next = free_blocks, .prev = NULL};
  if(free_blocks)
    free_links(free_blocks)->prev = block;
  free_blocks = block;
  block->free = 1;
}

static void remove_free(heap_block_t *block)
{
  free_links_t links = *free_links(block);
  if(links.prev)
    free_links(links.prev)->next = links.next;
  else
    free_blocks = links.next;
  if(links.next)
    free_links(links.next)->prev = links.prev;
  block->free = 0;
}

/**
 * @brief Add @p pages pages to the heap, as one free block.
 * @return 0 on success, negative on failure.
 */
static int heap_expand(u64 pages)
{
  u64 size = pages * PAGE_SIZE;

  /* After a failure, the pages already mapped serve the next call. */
  if(heap_next_va + size > KERNEL_MMIO_BASE ||
     !vmm_map_range_alloc(heap_next_va, pages, VMM_WRITE))
    return -1;

  heap_block_t *block = (heap_block_t *)heap_next_va;
  heap_next_va += size;
  block->magic = HEAP_BLOCK_MAGIC;
  block->size  = (u32)(size - HEAP_HEADER_SIZE);
  block->next  = NULL;
  block->prev  = heap_end;
  if(heap_end != NULL)
    heap_end->next = block;
  else
    heap_start = block;
  heap_end = block;
  add_free(block);

  heap_size += size;
  return 0;
}

static heap_block_t *find_free_block(u64 size)
{
  heap_block_t *b = free_blocks;
  while(b && b->size < size)
    b = free_links(b)->next;
  return b;
}

/**
 * @brief Split block if remaining space is sufficient.
 * @param block Block to split.
 * @param size Size for first part.
 */
static void split_block(heap_block_t *block, u64 size)
{
  u64 remaining = block->size - size;

  if(remaining <= HEAP_HEADER_SIZE + HEAP_MIN_ALLOC) {
    return;
  }

  heap_block_t *new_block =
      (heap_block_t *)((u8 *)block + HEAP_HEADER_SIZE + size);
  new_block->magic = HEAP_BLOCK_MAGIC;
  new_block->size  = (u32)(remaining - HEAP_HEADER_SIZE);
  new_block->prev  = block;
  new_block->next  = block->next;

  if(block->next != NULL) {
    block->next->prev = new_block;
  }
  if(block == heap_end) {
    heap_end = new_block;
  }

  block->size = (u32)size;
  block->next = new_block;
  add_free(new_block);
}

/** @brief Add the block that follows @p block to it. */
static void absorb_next(heap_block_t *block)
{
  const heap_block_t *next = block->next;
  block->size += HEAP_HEADER_SIZE + next->size;
  block->next = next->next;
  if(block->next != NULL)
    block->next->prev = block;
  else
    heap_end = block;
}

/** @brief Free a block, merged with the free blocks around it. */
static void release(heap_block_t *block)
{
  if(block->next != NULL && block->next->free) {
    remove_free(block->next);
    absorb_next(block);
  }
  if(block->prev != NULL && block->prev->free) {
    block->free = 1; /* a second kfree() finds it */
    absorb_next(block->prev);
  } else {
    add_free(block);
  }
}

void heap_init(void)
{
  if(heap_expand(HEAP_INITIAL_PAGES) != 0) {
    console_print("[HEAP] Init failed!\n");
    return;
  }

  console_printf(
      "[HEAP] %d KB at %x\n", (int)(heap_size / 1024), (u64)KERNEL_HEAP_BASE
  );
}

void *kmalloc(u64 size)
{
  if(size == 0 || size > HEAP_MAX_ALLOC)
    return NULL;

  size = (size + 15) & ~15ULL;
  if(size < HEAP_MIN_ALLOC)
    size = HEAP_MIN_ALLOC;

  heap_block_t *block = find_free_block(size);

  if(block == NULL) {
    u64 pages = (size + HEAP_HEADER_SIZE + PAGE_SIZE - 1) / PAGE_SIZE;
    if(heap_expand(pages > HEAP_EXPAND_PAGES ? pages : HEAP_EXPAND_PAGES) != 0)
      return NULL;
    block = heap_end;
  }

  remove_free(block);
  split_block(block, size);
  heap_used += block->size;

  return (void *)((u8 *)block + HEAP_HEADER_SIZE);
}

void *kzalloc(u64 size)
{
  void *ptr = kmalloc(size);
  if(ptr != NULL) {
    kzero(ptr, size);
  }
  return ptr;
}

void kfree(void *ptr)
{
  if(ptr == NULL) {
    return;
  }

  heap_block_t *block = (heap_block_t *)((u8 *)ptr - HEAP_HEADER_SIZE);

  /* Validate */
  if(block->magic != HEAP_BLOCK_MAGIC) {
    console_print("[HEAP] Bad free: invalid magic\n");
    return;
  }

  if(block->free) {
    console_print("[HEAP] Double free detected\n");
    return;
  }

  heap_used -= block->size;
  release(block);
}

void *krealloc(void *ptr, u64 new_size)
{
  if(ptr == NULL) {
    return kmalloc(new_size);
  }

  if(new_size == 0) {
    kfree(ptr);
    return NULL;
  }

  const heap_block_t *block =
      (const heap_block_t *)((u8 *)ptr - HEAP_HEADER_SIZE);

  if(block->magic != HEAP_BLOCK_MAGIC) {
    return NULL;
  }

  /* Current block is large enough */
  if(block->size >= new_size) {
    return ptr;
  }

  /* Allocate new and copy */
  void *new_ptr = kmalloc(new_size);
  if(new_ptr == NULL) {
    return NULL;
  }

  kmemcpy(new_ptr, ptr, block->size);

  kfree(ptr);
  return new_ptr;
}
