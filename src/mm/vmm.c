/**
 * @file src/mm/vmm.c
 * @brief x86_64 page tables: address spaces, mappings, fork and page faults.
 *
 * In the user half, an entry without ::VMM_PRESENT is either zero or a page to
 * give at the first access (::VMM_LAZY).
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/types.h>

#define TABLE_ENTRIES 512
#define USER_ENTRIES  256 /* of a PML4, the others are the kernel's */
#define TOP_LEVEL     4

/** @brief Lazy pages given at once (32 KiB): a fault costs more than a page. */
#define LAZY_GROUP 8

/** @brief Memory covered by a page table (2 MiB). */
#define TABLE_SPAN ((u64)TABLE_ENTRIES * PAGE_SIZE)

static u64 *kernel_pml4;
static u64  hhdm;

static u64 *entry_target(u64 entry)
{
  return phys_to_virt(entry & PAGE_FRAME_MASK);
}

static void *alloc_zeroed_page(void)
{
  void *page = pmm_alloc();
  if(page)
    kzero(phys_to_virt((u64)page), PAGE_SIZE);
  return page;
}

/**
 * @brief Entry of @p virt in the table of a level: 1 for its page, 2 for the
 * table that holds this entry.
 *
 * @param create Add the missing tables.
 * @return NULL if a table is missing, or if there is no memory for it.
 */
static u64 *find_level(u64 pml4_phys, u64 virt, int level, bool create)
{
  u64 *table = entry_target(pml4_phys);
  int  last  = 12 + 9 * (level - 1);
  for(int shift = 39; shift > last; shift -= 9) {
    u64 *entry = &table[(virt >> shift) & PAGE_TABLE_INDEX_MASK];
    if(!(*entry & VMM_PRESENT)) {
      void *page = create ? alloc_zeroed_page() : NULL;
      if(!page)
        return NULL;
      /* The entry of the page decides. */
      *entry = (u64)page | VMM_PRESENT | VMM_WRITE;
      if(virt < USER_SPACE_END)
        *entry |= VMM_USER;
    }
    table = entry_target(*entry);
  }
  return &table[(virt >> last) & PAGE_TABLE_INDEX_MASK];
}

static u64 *find_entry(u64 pml4_phys, u64 virt, bool create)
{
  return find_level(pml4_phys, virt, 1, create);
}

/** @brief Same as find_entry(), from the entry of the previous page. */
static u64 *next_entry(u64 *previous, u64 pml4_phys, u64 virt, bool create)
{
  if(previous && virt % TABLE_SPAN != 0)
    return previous + 1;
  return find_entry(pml4_phys, virt, create);
}

static bool owns_page(u64 entry)
{
  return (entry & VMM_PRESENT) && !(entry & VMM_MMIO);
}

void vmm_init(u64 hhdm_offset)
{
  hhdm = hhdm_offset;

  void *pml4_phys = alloc_zeroed_page();
  kernel_pml4     = phys_to_virt((u64)pml4_phys);

  const u64 *boot_pml4 = entry_target(cpu_read_cr3());
  for(int i = USER_ENTRIES; i < TABLE_ENTRIES; i++)
    kernel_pml4[i] = boot_pml4[i];

  vmm_switch((u64)pml4_phys);
}

bool vmm_map_in(u64 pml4_phys, u64 virt, u64 phys, u64 flags)
{
  u64 *entry = find_entry(pml4_phys, virt, true);
  if(!entry)
    return false;
  *entry = (phys & PAGE_FRAME_MASK) | flags | VMM_PRESENT;
  return true;
}

bool vmm_map_range_alloc(u64 virt_start, u64 count, u64 flags)
{
  u64  pml4_phys = cpu_read_cr3();
  u64 *entry     = NULL;
  for(u64 i = 0; i < count; i++) {
    entry = next_entry(entry, pml4_phys, virt_start + i * PAGE_SIZE, true);
    if(!entry)
      return false;
    if(*entry)
      continue;
    void *page = alloc_zeroed_page();
    if(!page)
      return false;
    *entry = (u64)page | flags | VMM_PRESENT;
  }
  return true;
}

bool vmm_map_range_lazy(u64 virt_start, u64 count, u64 flags)
{
  /* Refuse now what would end in a kill at the first access. */
  if(count > pmm_get_free() / PAGE_SIZE)
    return false;

  u64  pml4_phys = cpu_read_cr3();
  u64 *entry     = NULL;
  for(u64 i = 0; i < count; i++) {
    entry = next_entry(entry, pml4_phys, virt_start + i * PAGE_SIZE, true);
    if(!entry)
      return false;
    if(!*entry)
      *entry = (flags & ~VMM_PRESENT) | VMM_LAZY;
  }
  return true;
}

static bool is_empty(const u64 *table)
{
  for(int i = 0; i < TABLE_ENTRIES; i++)
    if(table[i])
      return false;
  return true;
}

void vmm_unmap_range(u64 virt_start, u64 count)
{
  u64 end = virt_start + count * PAGE_SIZE;
  for(u64 virt = virt_start, next; virt < end; virt = next) {
    next       = (virt / TABLE_SPAN + 1) * TABLE_SPAN;
    u64 *table = find_level(cpu_read_cr3(), virt, 2, false);
    if(!table || !*table)
      continue;

    u64 *entries = entry_target(*table);
    for(u64 page = virt; page < next && page < end; page += PAGE_SIZE) {
      u64 *entry = &entries[(page >> 12) & PAGE_TABLE_INDEX_MASK];
      u64  old   = *entry;
      *entry     = 0;
      if(old & VMM_PRESENT)
        cpu_invlpg(page);
      if(owns_page(old))
        pmm_free((void *)(old & PAGE_FRAME_MASK));
    }
    if(is_empty(entries)) {
      void *page = (void *)(*table & PAGE_FRAME_MASK);
      *table     = 0;
      cpu_invlpg(virt); /* the processor also caches the tables */
      pmm_free(page);
    }
  }
}

void vmm_protect_range(u64 virt_start, u64 count, bool writable)
{
  u64  pml4_phys = cpu_read_cr3();
  u64  end       = virt_start + count * PAGE_SIZE;
  u64 *entry     = NULL;
  for(u64 virt = virt_start; virt < end; virt += PAGE_SIZE) {
    entry = next_entry(entry, pml4_phys, virt, false);
    if(!entry) {
      virt |= TABLE_SPAN - PAGE_SIZE;
      continue;
    }
    if(!*entry)
      continue;
    *entry &= ~(VMM_WRITE | VMM_COW);
    if(writable) {
      bool shared = owns_page(*entry) &&
                    pmm_is_shared((void *)(*entry & PAGE_FRAME_MASK));
      *entry |= shared ? VMM_COW : VMM_WRITE;
    }
    cpu_invlpg(virt);
  }
}

u64 vmm_get_phys(u64 virt)
{
  const u64 *entry = find_entry(cpu_read_cr3(), virt, false);
  if(!entry || !(*entry & VMM_PRESENT))
    return 0;
  return (*entry & PAGE_FRAME_MASK) | (virt & PAGE_OFFSET_MASK);
}

bool vmm_is_user_writable(u64 virt)
{
  const u64  required = VMM_PRESENT | VMM_WRITE | VMM_USER;
  const u64 *entry    = find_entry(cpu_read_cr3(), virt, false);
  return entry && (*entry & required) == required;
}

static void give_lazy_page(u64 *entry)
{
  if(!(*entry & VMM_LAZY))
    return;
  void *page = alloc_zeroed_page();
  if(page)
    *entry = (u64)page | (*entry & ~VMM_LAZY) | VMM_PRESENT;
}

bool vmm_handle_fault(u64 virt, bool write)
{
  if(virt >= USER_SPACE_END)
    return false;
  u64 *entry = find_entry(cpu_read_cr3(), virt, false);
  if(!entry)
    return false;

  if(*entry & VMM_LAZY) {
    u64 *group = entry - (virt / PAGE_SIZE) % LAZY_GROUP;
    give_lazy_page(entry);
    for(int i = 0; i < LAZY_GROUP && (*entry & VMM_PRESENT); i++)
      give_lazy_page(&group[i]);
    return *entry & VMM_PRESENT;
  }

  if(!write || !(*entry & VMM_COW))
    return false;
  void *shared = (void *)(*entry & PAGE_FRAME_MASK);
  void *page   = shared; /* the other owners may be gone */
  if(pmm_is_shared(shared)) {
    page = pmm_alloc();
    if(!page)
      return false;
    kmemcpy(phys_to_virt((u64)page), phys_to_virt((u64)shared), PAGE_SIZE);
    pmm_free(shared);
  }
  *entry = (u64)page | (*entry & ~(PAGE_FRAME_MASK | VMM_COW)) | VMM_WRITE;
  cpu_invlpg(virt);
  return true;
}

void vmm_switch(u64 pml4_phys)
{
  cpu_write_cr3(pml4_phys);
}

u64 vmm_get_hhdm(void)
{
  return hhdm;
}

u64 vmm_get_current_pml4(void)
{
  return cpu_read_cr3() & PAGE_FRAME_MASK;
}

u64 vmm_create_address_space(void)
{
  void *pml4_phys = alloc_zeroed_page();
  if(!pml4_phys)
    return 0;

  u64 *pml4 = phys_to_virt((u64)pml4_phys);
  for(int i = USER_ENTRIES; i < TABLE_ENTRIES; i++)
    pml4[i] = kernel_pml4[i];
  return (u64)pml4_phys;
}

/** @brief Copy the user part of a table. The pages get a second owner. */
static bool clone_table(u64 *dst, u64 *src, int level)
{
  int count = level == TOP_LEVEL ? USER_ENTRIES : TABLE_ENTRIES;
  for(int i = 0; i < count; i++) {
    if(!src[i])
      continue;
    if(level == 1) {
      if(owns_page(src[i])) {
        pmm_share((void *)(src[i] & PAGE_FRAME_MASK));
        if(src[i] & VMM_WRITE)
          src[i] = (src[i] & ~VMM_WRITE) | VMM_COW;
      }
      dst[i] = src[i];
      continue;
    }
    void *page = alloc_zeroed_page();
    if(!page)
      return false;
    dst[i] = (u64)page | (src[i] & ~PAGE_FRAME_MASK);
    if(!clone_table(phys_to_virt((u64)page), entry_target(src[i]), level - 1))
      return false;
  }
  return true;
}

/** @brief Free what the user part of a table maps, but not the table. */
static void free_table(const u64 *table, int level)
{
  int count = level == TOP_LEVEL ? USER_ENTRIES : TABLE_ENTRIES;
  for(int i = 0; i < count; i++) {
    if(!owns_page(table[i]))
      continue;
    if(level > 1)
      free_table(entry_target(table[i]), level - 1);
    pmm_free((void *)(table[i] & PAGE_FRAME_MASK));
  }
}

u64 vmm_clone_address_space(u64 src_pml4_phys)
{
  u64 dst_pml4_phys = vmm_create_address_space();
  if(!dst_pml4_phys)
    return 0;

  bool ok = clone_table(
      entry_target(dst_pml4_phys), entry_target(src_pml4_phys), TOP_LEVEL
  );
  /* The pages of the source are now read-only. */
  if(vmm_get_current_pml4() == src_pml4_phys)
    vmm_switch(src_pml4_phys);
  if(ok)
    return dst_pml4_phys;

  vmm_destroy_user_mappings(dst_pml4_phys);
  return 0;
}

void vmm_destroy_user_mappings(u64 pml4_phys)
{
  free_table(entry_target(pml4_phys), TOP_LEVEL);
  pmm_free((void *)pml4_phys);
}

void vmm_clear_user_mappings(u64 pml4_phys)
{
  u64 *pml4 = entry_target(pml4_phys);
  free_table(pml4, TOP_LEVEL);
  kzero(pml4, USER_ENTRIES * sizeof(u64));
  vmm_switch(pml4_phys); /* flush the TLB */
}

bool vmm_is_user_ptr(const void *ptr)
{
  return (u64)ptr < USER_SPACE_END;
}

bool vmm_is_user_range(const void *ptr, u64 size)
{
  u64 end = (u64)ptr + size;
  return end >= (u64)ptr && end <= USER_SPACE_END;
}
