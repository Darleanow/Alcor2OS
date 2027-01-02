/**
 * @file include/alcor2/mm/vmm.h
 * @brief Virtual memory manager (paging).
 *
 * x86_64 page table management for kernel and per-process address spaces.
 */

#ifndef ALCOR2_VMM_H
#define ALCOR2_VMM_H

#include <alcor2/types.h>

/** @name Page table entry flags
 * @{ */
#define VMM_PRESENT (1ULL << 0)
#define VMM_WRITE   (1ULL << 1)
#define VMM_USER    (1ULL << 2)
/** Write-combining: with PWT and PCD clear, the PAT bit selects entry 4, set by
 * cpu_init_pat(). Only for a 4 KiB page: in the tables above, it is PS. */
#define VMM_WC (1ULL << 7)
/** @} */

/** @name Page table entry flags ignored by the processor
 * @{ */
#define VMM_MMIO (1ULL << 9)  /**< Not memory: never freed or copied. */
#define VMM_COW  (1ULL << 10) /**< Writable, but copied first if shared. */
#define VMM_LAZY (1ULL << 11) /**< Not present, zeroed at the first access. */
/** @} */

/** @brief Kernel higher-half base address. */
#define KERNEL_BASE 0xFFFFFFFF80000000ULL

/**
 * @brief Initialize the virtual memory manager.
 * @param hhdm_offset Higher-half direct map offset.
 */
void vmm_init(u64 hhdm_offset);

/**
 * @brief Map zeroed pages in the current address space.
 *
 * Skips the pages that are already mapped.
 *
 * @param virt_start First virtual address (page-aligned).
 * @param count      Number of 4 KiB pages.
 * @param flags      ::VMM_WRITE, ::VMM_USER...
 * @return false if there is not enough memory. Some pages can be mapped.
 */
bool vmm_map_range_alloc(u64 virt_start, u64 count, u64 flags);

/** @brief Same as vmm_map_range_alloc(), but a page only takes memory at its
 * first access, in vmm_handle_fault(). */
bool vmm_map_range_lazy(u64 virt_start, u64 count, u64 flags);

/** @brief Unmap pages of the current address space and give up their memory. */
void vmm_unmap_range(u64 virt_start, u64 count);

/** @brief Allow or forbid writes to the mapped pages of a range. */
void vmm_protect_range(u64 virt_start, u64 count, bool writable);

/**
 * @brief Get physical address for virtual address.
 * @param virt Virtual address.
 * @return Physical address or 0 if not mapped.
 */
u64 vmm_get_phys(u64 virt);

/** @brief Whether user code can write to this page without a fault. */
bool vmm_is_user_writable(u64 virt);

/**
 * @brief Give the page of a lazy mapping, or copy a shared page on a write.
 * @return false if the access is not allowed, or if the memory is full.
 */
bool vmm_handle_fault(u64 virt, bool write);

/**
 * @brief Switch to a different page table.
 * @param pml4_phys Physical address of PML4.
 */
void vmm_switch(u64 pml4_phys);

/**
 * @brief Get the higher-half direct map offset.
 * @return HHDM offset.
 */
u64 vmm_get_hhdm(void);

/**
 * @brief Create a new address space (new PML4).
 * @return Physical address of the new PML4.
 */
u64 vmm_create_address_space(void);

/**
 * @brief Map a page in a specific address space.
 * @param pml4_phys Physical address of PML4.
 * @param virt Virtual address.
 * @param phys Physical address.
 * @param flags Page flags.
 */
bool vmm_map_in(u64 pml4_phys, u64 virt, u64 phys, u64 flags);

/**
 * @brief Clone user mappings for fork.
 *
 * The pages are shared until one side writes to them (::VMM_COW).
 *
 * @return Physical address of the new PML4, 0 if the memory is full.
 */
u64 vmm_clone_address_space(u64 src_pml4_phys);

/** @brief Free an address space: user pages, tables and PML4. */
void vmm_destroy_user_mappings(u64 pml4_phys);

/** @brief Free the user pages and tables but keep the address space, for
 * execve(). */
void vmm_clear_user_mappings(u64 pml4_phys);

/**
 * @brief Get the current CR3 (PML4) value.
 * @return Current PML4 physical address.
 */
u64 vmm_get_current_pml4(void);

/**
 * @brief Convert physical address to virtual (HHDM).
 * @param phys Physical address.
 * @return Virtual address in HHDM region.
 */
static inline void *phys_to_virt(u64 phys)
{
  return (void *)(phys + vmm_get_hhdm());
}

/**
 * @brief Check if pointer is in user space.
 * @param ptr Pointer to check.
 * @return true if in user address range.
 */
bool vmm_is_user_ptr(const void *ptr);

/**
 * @brief Check if range is in user space.
 * @param ptr  Start of range.
 * @param size Size in bytes.
 * @return true if entire range is in user address space.
 */
bool vmm_is_user_range(const void *ptr, u64 size);

#endif
