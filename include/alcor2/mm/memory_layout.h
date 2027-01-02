/**
 * @file include/alcor2/mm/memory_layout.h
 * @brief Virtual memory layout constants for x86_64.
 *
 * Defines the memory map for both kernel and user space.
 * All magic addresses should be defined here.
 */

#ifndef ALCOR2_MEMORY_LAYOUT_H
#define ALCOR2_MEMORY_LAYOUT_H

#include <alcor2/types.h>

/** @name Kernel Virtual Address Space
 * Higher-half kernel mapping (0xFFFF800000000000 and above)
 * @{ */

/* Limine loads the kernel anywhere in the last 2 GiB, and maps the physical
 * memory from a random address of the first 16 TiB. The heap is between them,
 * in one entry of the top page table. */

/** @brief First address of the kernel heap. */
#define KERNEL_HEAP_BASE 0xFFFFE00000000000ULL

/** @brief End of the kernel heap, 512 GiB later. */
#define KERNEL_HEAP_END 0xFFFFE08000000000ULL

/** @} */

/** @name User Virtual Address Space
 * User space occupies 0x0000000000000000 to 0x00007FFFFFFFFFFF.
 * @{ */

/** @brief User space end (canonical address limit) */
#define USER_SPACE_END 0x00007FFFFFFFF000ULL

/** @brief User stack top (grows downward) */
#define USER_STACK_TOP 0x00007FFF00000000ULL

/** @brief Lowest address of the user stack, 8 MiB. */
#define USER_STACK_BASE (USER_STACK_TOP - (8ULL * 1024 * 1024))

/* 16 GiB, must stay below USER_SPACE_END */
#define USER_MMAP_BASE 0x0000000400000000ULL

/** @} */

/** @name Page Table Manipulation
 * @{ */

/** @brief Page frame number mask (bits 12-51) */
#define PAGE_FRAME_MASK 0x000FFFFFFFFFF000ULL

/** @brief Page offset mask (bits 0-11) */
#define PAGE_OFFSET_MASK 0x0000000000000FFFULL

/** @brief Page table index mask (9 bits) */
#define PAGE_TABLE_INDEX_MASK 0x1FF

/** @brief Start of the page that holds @p address. */
static inline u64 page_align_down(u64 address)
{
  return address & ~PAGE_OFFSET_MASK;
}

/** @brief First page boundary from @p address on. */
static inline u64 page_align_up(u64 address)
{
  return page_align_down(address + PAGE_OFFSET_MASK);
}

/** @} */

/** @name Special Values
 * @{ */

/** @brief All bits set (used for bitmap initialization) */
#define ALL_BITS_SET 0xFFFFFFFFFFFFFFFFULL

/** @} */

#endif /* ALCOR2_MEMORY_LAYOUT_H */
