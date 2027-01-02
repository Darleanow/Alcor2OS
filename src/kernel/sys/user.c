/**
 * @file src/kernel/sys/user.c
 * @brief Checked access to the memory of the calling process.
 */

#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/proc.h>
#include <alcor2/sys/user.h>

#define USER_STRING_MAX 4096

static bool user_page_ok(u64 address, bool write)
{
  if(!vmm_get_phys(address) && !proc_handle_page_fault(address, 0))
    return false;
  return !write || vmm_is_user_writable(address) ||
         proc_handle_page_fault(address, PF_ERROR_PRESENT | PF_ERROR_WRITE);
}

static bool user_pages_ok(u64 ptr, u64 size, bool write)
{
  if(!ptr || !vmm_is_user_range((void *)ptr, size))
    return false;
  for(u64 page = ptr & ~PAGE_OFFSET_MASK; page < ptr + size; page += PAGE_SIZE)
    if(!user_page_ok(page, write))
      return false;
  return true;
}

bool user_range_ok(u64 ptr, u64 size)
{
  return user_pages_ok(ptr, size, false);
}

bool user_range_writable(u64 ptr, u64 size)
{
  return user_pages_ok(ptr, size, true);
}

bool user_string_ok(u64 ptr)
{
  const char *s = (const char *)ptr;
  for(u64 i = 0; i < USER_STRING_MAX; i++) {
    bool new_page = i == 0 || ((ptr + i) & PAGE_OFFSET_MASK) == 0;
    if(new_page && !user_range_ok(ptr + i, 1))
      return false;
    if(!s[i])
      return true;
  }
  return false;
}

i64 copy_to_user(u64 dst, const void *src, u64 size)
{
  if(!user_range_writable(dst, size))
    return -EFAULT;
  kmemcpy((void *)dst, src, size);
  return 0;
}

i64 copy_from_user(void *dst, u64 src, u64 size)
{
  if(!user_range_ok(src, size))
    return -EFAULT;
  kmemcpy(dst, (const void *)src, size);
  return 0;
}
