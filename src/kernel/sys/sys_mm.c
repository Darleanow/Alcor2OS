/**
 * @file src/kernel/sys/sys_mm.c
 * @brief Memory syscalls: `mmap`, `mprotect`, `munmap`, `brk`.
 *
 * Page alignment, prot -> PTE flags, filling file-backed pages through the VFS,
 * and anonymous pages that take memory at their first access.
 */

#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/internal.h>

#define MAP_SHARED      0x01
#define MAP_PRIVATE     0x02
#define MAP_FIXED       0x10
#define MAP_ANONYMOUS   0x20

#define PROT_NONE       0x00
#define PROT_READ       0x01
#define PROT_WRITE      0x02
#define PROT_EXEC       0x04

#define PAGE_MASK_LOCAL (PAGE_SIZE - 1)

static inline u64 page_align_down(u64 value)
{
  return value & ~PAGE_MASK_LOCAL;
}

static inline u64 page_align_up(u64 value)
{
  return (value + PAGE_MASK_LOCAL) & ~PAGE_MASK_LOCAL;
}

static u64 build_vmm_flags(u64 prot)
{
  return prot & PROT_WRITE ? VMM_USER | VMM_WRITE : VMM_USER;
}

static void fill_file_backed_pages(u64 base, u64 length, i64 fd, u64 offset)
{
  i64 saved_pos = vfs_seek(fd, 0, SEEK_CUR);
  vfs_seek(fd, (i64)offset, SEEK_SET);

  for(u64 map_off = 0; map_off < length;) {
    u64 page_virt = base + map_off;
    u64 phys      = vmm_get_phys(page_virt);
    if(!phys)
      break;
    u8 *dst        = phys_to_virt(phys);
    u64 page_local = map_off & PAGE_MASK_LOCAL;
    u64 chunk      = PAGE_SIZE - page_local;
    if(chunk > length - map_off)
      chunk = length - map_off;

    i64 n = vfs_read(fd, dst + page_local, chunk);
    if(n <= 0)
      break;
    map_off += (u64)n;
  }

  vfs_seek(fd, saved_pos, SEEK_SET);
}

kern_err_t
    sys_mmap(u64 addr, u64 length, u64 prot, u64 flags, u64 fd, u64 offset)
{
  if(length == 0)
    return -EINVAL;

  proc_t *p = proc_leader(proc_current());
  if(!p)
    return -ENOMEM;

  const bool fixed = (flags & MAP_FIXED) != 0;
  if(fixed && addr == 0)
    return -EINVAL;

  u64 aligned_len = page_align_up(length);
  if(aligned_len < length)
    return -ENOMEM;

  u64 base = (fixed && addr != 0) ? page_align_down(addr)
                                  : page_align_down(p->mmap_base);
  u64 end  = base + aligned_len;
  if(end < base || end > USER_SPACE_END)
    return -ENOMEM;

  bool is_anon = (flags & MAP_ANONYMOUS) != 0 || fd == (u64)-1;
  if(!is_anon && (offset & PAGE_MASK_LOCAL))
    return -EINVAL;

  u64 map_flags = build_vmm_flags(prot);
  u64 count     = aligned_len / PAGE_SIZE;

  /* MAP_FIXED replaces what is there with zeroed pages. */
  if(fixed)
    vmm_unmap_range(base, count);

  bool mapped = is_anon ? vmm_map_range_lazy(base, count, map_flags)
                        : vmm_map_range_alloc(base, count, map_flags);
  if(!mapped) {
    vmm_unmap_range(base, count);
    return -ENOMEM;
  }

  if(!fixed)
    p->mmap_base = end;
  if(!is_anon)
    fill_file_backed_pages(base, length, (i64)fd, offset);

  return (kern_err_t)base;
}

kern_err_t sys_mprotect(u64 addr, u64 len, u64 prot, u64 a4, u64 a5, u64 a6)
{
  (void)a4;
  (void)a5;
  (void)a6;

  if(len == 0)
    return 0;

  if(!vmm_is_user_range((void *)addr, len))
    return -ENOMEM;

  u64 aligned_start = page_align_down(addr);
  u64 aligned_end   = page_align_up(addr + len);
  vmm_protect_range(
      aligned_start, (aligned_end - aligned_start) / PAGE_SIZE,
      prot & PROT_WRITE
  );
  return 0;
}

kern_err_t sys_munmap(u64 addr, u64 len, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;

  if(len == 0)
    return 0;
  if(!vmm_is_user_range((void *)addr, len))
    return -EINVAL;

  u64 aligned_start = page_align_down(addr);
  u64 aligned_end   = page_align_up(addr + len);
  vmm_unmap_range(aligned_start, (aligned_end - aligned_start) / PAGE_SIZE);
  return 0;
}

kern_err_t sys_brk(u64 addr, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;

  proc_t *p = proc_leader(proc_current());
  if(!p)
    return 0;

  if(addr == 0)
    return (kern_err_t)p->program_break;

  if(addr > p->program_break) {
    u64 old_end = page_align_up(p->program_break);
    u64 new_end = page_align_up(addr);

    /* Keeps the pages of an earlier call that ran out of memory. */
    if(addr > USER_MMAP_BASE ||
       !vmm_map_range_lazy(
           old_end, (new_end - old_end) / PAGE_SIZE, VMM_WRITE | VMM_USER
       ))
      return (kern_err_t)p->program_break;
    p->program_break = addr;
  }
  return (kern_err_t)p->program_break;
}
