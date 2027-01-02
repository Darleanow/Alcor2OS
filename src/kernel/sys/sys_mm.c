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

#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20

#define PROT_NONE     0x00
#define PROT_READ     0x01
#define PROT_WRITE    0x02
#define PROT_EXEC     0x04

static u64 build_vmm_flags(u64 prot)
{
  return prot & PROT_WRITE ? VMM_USER | VMM_WRITE : VMM_USER;
}

/** @brief Whether the file @p fd can be copied in a new mapping. */
static i64 check_file(i64 fd, u64 prot, u64 flags, u64 offset)
{
  i64 open_flags = vfs_get_flags(fd);
  if(open_flags < 0)
    return open_flags;
  if((open_flags & O_ACCMODE) == O_WRONLY)
    return -EACCES;
  vfs_stat_t st;
  i64        ret = vfs_fstat(fd, &st);
  if(ret < 0)
    return ret;
  /* What a program writes in the memory never goes to the file. */
  if(st.type != VFS_FILE || ((flags & MAP_SHARED) && (prot & PROT_WRITE)))
    return -ENODEV;
  return offset % PAGE_SIZE ? -EINVAL : 0;
}

/** @brief Read a file in mapped pages. They stay zeroed after its end. */
static i64 read_file_pages(u64 base, u64 length, i64 fd, u64 offset)
{
  u64 done = 0;
  while(done < length) {
    u64 in_page = done % PAGE_SIZE;
    u64 chunk   = PAGE_SIZE - in_page;
    if(chunk > length - done)
      chunk = length - done;
    u8 *page = phys_to_virt(vmm_get_phys(base + done - in_page));
    i64 n    = vfs_pread(fd, page + in_page, chunk, (i64)(offset + done));
    if(n <= 0)
      return n;
    done += (u64)n;
  }
  return 0;
}

kern_err_t
    sys_mmap(u64 addr, u64 length, u64 prot, u64 flags, u64 fd, u64 offset)
{
  proc_t *p = proc_leader(proc_current());
  if(!p)
    return -ENOMEM;

  const bool fixed   = (flags & MAP_FIXED) != 0;
  const bool is_file = (flags & MAP_ANONYMOUS) == 0;
  if(length == 0 || (fixed && addr < PAGE_SIZE))
    return -EINVAL;
  i64 ret = is_file ? check_file((i64)fd, prot, flags, offset) : 0;
  if(ret < 0)
    return ret;

  u64 size = page_align_up(length);
  u64 base = page_align_down(fixed ? addr : p->mmap_base);
  if(size < length || base > USER_STACK_BASE || size > USER_STACK_BASE - base)
    return -ENOMEM;

  u64 map_flags = build_vmm_flags(prot);
  u64 count     = size / PAGE_SIZE;

  /* MAP_FIXED replaces what is there with zeroed pages. */
  if(fixed)
    vmm_unmap_range(base, count);

  bool mapped = is_file ? vmm_map_range_alloc(base, count, map_flags)
                        : vmm_map_range_lazy(base, count, map_flags);
  ret         = mapped ? 0 : -ENOMEM;
  if(mapped && is_file)
    ret = read_file_pages(base, length, (i64)fd, offset);
  if(ret < 0) {
    vmm_unmap_range(base, count);
    return ret;
  }

  if(!fixed)
    p->mmap_base = base + size;
  return (kern_err_t)base;
}

kern_err_t sys_mprotect(u64 addr, u64 len, u64 prot, u64, u64, u64)
{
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

kern_err_t sys_munmap(u64 addr, u64 len, u64, u64, u64, u64)
{
  if(len == 0)
    return 0;
  if(!vmm_is_user_range((void *)addr, len))
    return -EINVAL;

  u64 aligned_start = page_align_down(addr);
  u64 aligned_end   = page_align_up(addr + len);
  vmm_unmap_range(aligned_start, (aligned_end - aligned_start) / PAGE_SIZE);
  return 0;
}

kern_err_t sys_brk(u64 addr, u64, u64, u64, u64, u64)
{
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
