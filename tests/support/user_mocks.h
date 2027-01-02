/* User memory checks for tests that only mock vmm_is_user_range(). */

#ifndef ALCOR2_USER_MOCKS_H
#define ALCOR2_USER_MOCKS_H

#include <alcor2/errno.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/sys/user.h>
#include <string.h>

/* Not every test mocks it. */
bool vmm_is_user_ptr(const void *ptr) __attribute__((weak));

bool user_range_ok(u64 ptr, u64 size)
{
  return ptr && vmm_is_user_range((void *)ptr, size);
}

bool user_range_writable(u64 ptr, u64 size)
{
  return user_range_ok(ptr, size);
}

bool user_string_ok(u64 ptr)
{
  return ptr && (!vmm_is_user_ptr || vmm_is_user_ptr((void *)ptr));
}

i64 copy_to_user(u64 dst, const void *src, u64 size)
{
  if(!user_range_ok(dst, size))
    return -EFAULT;
  memcpy((void *)dst, src, size);
  return 0;
}

i64 copy_from_user(void *dst, u64 src, u64 size)
{
  if(!user_range_ok(src, size))
    return -EFAULT;
  memcpy(dst, (const void *)src, size);
  return 0;
}

#endif
