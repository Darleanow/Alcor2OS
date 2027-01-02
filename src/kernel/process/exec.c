/**
 * @file src/kernel/process/exec.c
 * @brief Programs: start one in a process, load its pages on demand.
 */

#include <alcor2/arch/cpu.h>
#include <alcor2/errno.h>
#include <alcor2/fs/file_cache.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/mm/pmm.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/elf.h>
#include <alcor2/proc/signal.h>

#include "internal.h"

/* Keys of the auxiliary vector. */
enum
{
  AT_NULL   = 0,
  AT_PHDR   = 3,
  AT_PHENT  = 4,
  AT_PHNUM  = 5,
  AT_PAGESZ = 6,
  AT_ENTRY  = 9,
  AT_UID    = 11,
  AT_EUID   = 12,
  AT_GID    = 13,
  AT_EGID   = 14,
};

/** @brief Page tables that a new stack can need, at most. */
#define STACK_TABLE_PAGES 4

/** @brief RFLAGS of a new program: interrupts on, and the bit always set. */
#define RFLAGS_START 0x202

void proc_release_image(proc_t *p)
{
  elf_image_release(p->elf_image);
  p->elf_image = NULL;
}

static void *alloc_zeroed_page(void)
{
  void *phys = pmm_alloc();
  if(phys)
    kzero(phys_to_virt((u64)phys), PAGE_SIZE);
  return phys;
}

static bool
    read_image_range(const elf_image_t *image, u8 *dest, u64 offset, u64 length)
{
  while(length) {
    u64 in_page = offset & (PAGE_SIZE - 1ULL);
    u64 chunk   = PAGE_SIZE - in_page;
    if(chunk > length)
      chunk = length;

    u64 phys;
    i64 rc = file_cache_get_page(
        image->file, image->mount_id, image->ino, offset - in_page,
        image->file_size, &phys
    );
    if(rc == -ENOMEM || rc == -EAGAIN) {
      if(vfs_file_ref_read_at(image->file, dest, chunk, offset) != (i64)chunk)
        return false;
    } else if(rc < 0) {
      return false;
    } else {
      kmemcpy(dest, (const u8 *)phys_to_virt(phys) + in_page, chunk);
    }
    dest += chunk;
    offset += chunk;
    length -= chunk;
  }
  return true;
}

/** @brief Whether a page of memory only holds aligned content of the file. */
static bool is_file_page(const elf_load_segment_t *seg, u64 page)
{
  return page >= seg->vaddr && page + PAGE_SIZE <= seg->vaddr + seg->filesz &&
         (seg->file_offset + (page - seg->vaddr)) % PAGE_SIZE == 0;
}

/**
 * @brief Get the page of an executable at address @p page.
 *
 * @param flags Set to the access that the segment allows.
 * @return Physical address, NULL if there is no segment there or on error.
 */
static void *load_image_page(const elf_image_t *image, u64 page, u64 *flags)
{
  void *phys = NULL;
  u64   end  = page + PAGE_SIZE;
  *flags     = VMM_USER;

  /* Adjacent segments can share a page. Leave gaps and BSS zeroed. */
  for(u16 i = 0; i < image->segment_count; i++) {
    const elf_load_segment_t *seg = &image->segments[i];
    if(end <= seg->vaddr || page >= seg->vaddr + seg->memsz)
      continue;

    u64 cached;
    if(is_file_page(seg, page) &&
       file_cache_get_page(
           image->file, image->mount_id, image->ino,
           seg->file_offset + (page - seg->vaddr), image->file_size, &cached
       ) == 0) {
      pmm_share((void *)cached);
      if(seg->flags & PF_W)
        *flags |= VMM_COW;
      return (void *)cached;
    }

    if(!phys) {
      phys = alloc_zeroed_page();
      if(!phys)
        return NULL;
    }
    if(seg->flags & PF_W)
      *flags |= VMM_WRITE;

    u64 start = page > seg->vaddr ? page : seg->vaddr;
    u64 stop  = seg->vaddr + seg->filesz;
    if(stop > end)
      stop = end;
    if(start >= stop)
      continue;

    u8 *dest   = (u8 *)phys_to_virt((u64)phys) + (start - page);
    u64 offset = seg->file_offset + (start - seg->vaddr);
    if(!read_image_range(image, dest, offset, stop - start)) {
      pmm_free(phys);
      return NULL;
    }
  }
  return phys;
}

bool proc_handle_page_fault(u64 address, u64 error_code)
{
  if(!current_proc || (error_code & PF_ERROR_RESERVED))
    return false;
  if(vmm_handle_fault(address, error_code & PF_ERROR_WRITE))
    return true;
  if(error_code & PF_ERROR_PRESENT)
    return false;

  const proc_t *owner = proc_leader(current_proc);
  u64           page  = address & ~(PAGE_SIZE - 1ULL);
  u64           flags = VMM_USER | VMM_WRITE;
  void         *phys  = NULL;
  if(address >= USER_STACK_BASE && address < USER_STACK_TOP)
    phys = alloc_zeroed_page();
  else if(owner->elf_image)
    phys = load_image_page(owner->elf_image, page, &flags);

  if(!phys)
    return false;
  /* Another thread can have loaded the page during a disk read. */
  bool mapped = vmm_get_phys(page) != 0;
  if(!mapped && vmm_map_in(owner->cr3, page, (u64)phys, flags))
    return true;

  pmm_free(phys);
  return mapped;
}

void proc_detach_vfork_mm(proc_t *p)
{
  if(p->vfork_private_cr3) {
    p->cr3               = p->vfork_private_cr3;
    p->vfork_private_cr3 = 0;
    vmm_switch(p->cr3);
  }
}

void proc_vfork_wake_parent(const proc_t *child)
{
  proc_t *parent = proc_get(child->parent_pid);
  if(!parent || parent->vfork_waiting_for != child->pid)
    return;
  parent->vfork_waiting_for = 0;
  proc_wakeup(&parent->vfork_waiting_for);
}

static int count_strings(char *const strings[], u64 *bytes)
{
  int count = 0;
  for(; strings[count]; count++)
    *bytes += kstrlen(strings[count]) + 1;
  return count;
}

/** @brief Copy strings to @p *text and their addresses to @p slot. */
static u64 *put_strings(u64 *slot, char **text, char *const strings[])
{
  for(int i = 0; strings[i]; i++) {
    u64 size = kstrlen(strings[i]) + 1;
    kmemcpy(*text, strings[i], size);
    *slot++ = (u64)*text;
    *text += size;
  }
  *slot++ = 0;
  return slot;
}

/** @brief What the stack of a new program holds (System V AMD64 ABI). */
typedef struct
{
  int argc;
  u64 text;  /**< Address of the strings, at the top. */
  u64 start; /**< Address of argc, then argv, envp and the auxiliary vector. */
} start_stack_t;

static start_stack_t
    measure_stack(char *const argv[], char *const envp[], u64 auxv_size)
{
  u64 bytes = 0;
  int argc  = count_strings(argv, &bytes);
  int envc  = count_strings(envp, &bytes);
  u64 slots = (u64)argc + (u64)envc + 3; /* argc and two NULL */
  u64 text  = USER_STACK_TOP - bytes;
  u64 start = (text - slots * sizeof(u64) - auxv_size) & ~0xFULL;
  return (start_stack_t) {.argc = argc, .text = text, .start = start};
}

/**
 * @brief Replace the memory of the current process with a program.
 *
 * Fails only before the old program is gone.
 */
static i64 load_program(
    proc_t *p, const char *path, i64 fd, char *const argv[], char *const envp[]
)
{
  elf_info_t   info;
  elf_image_t *image;
  i64          ret = elf_load(fd, &info, &image);
  if(ret < 0)
    return ret;

  const u64 auxv[] = {
      AT_PHDR,   info.phdr,  AT_PHENT, sizeof(Elf64_Phdr),
      AT_PHNUM,  info.phnum, AT_ENTRY, info.entry,
      AT_PAGESZ, PAGE_SIZE,  AT_UID,   0,
      AT_EUID,   0,          AT_GID,   0,
      AT_EGID,   0,          AT_NULL,  0,
  };
  start_stack_t stack = measure_stack(argv, envp, sizeof(auxv));
  u64           base  = page_align_down(stack.start);
  u64           pages = (USER_STACK_TOP - base) / PAGE_SIZE;
  if(pages + STACK_TABLE_PAGES > pmm_get_free() / PAGE_SIZE) {
    elf_image_release(image);
    return -ENOMEM;
  }

  if(p->vfork_private_cr3)
    proc_detach_vfork_mm(p);
  else
    vmm_clear_user_mappings(p->cr3);
  proc_release_image(p);
  p->elf_image = image;

  (void)vmm_map_range_alloc(base, pages, VMM_WRITE | VMM_USER);
  u64  *slot = (u64 *)stack.start;
  char *text = (char *)stack.text;
  *slot++    = (u64)stack.argc;
  slot       = put_strings(slot, &text, argv);
  slot       = put_strings(slot, &text, envp);
  kmemcpy(slot, auxv, sizeof(auxv));

  p->program_break = page_align_up(info.end);
  p->mmap_base     = USER_MMAP_BASE;
  p->user_rip      = info.entry;
  p->user_rsp      = stack.start;
  p->user_rflags   = RFLAGS_START;
  kstrncpy(p->name, path, PROC_NAME_MAX);
  kstrncpy(p->exe_path, path, PROC_EXE_PATH_MAX);
  return 0;
}

i64 proc_exec(const char *path, i64 fd, char *const argv[], char *const envp[])
{
  proc_t *p = current_proc;
  if(p->leader || p->thread_count > 1)
    return -EBUSY;
  i64 ret = load_program(p, path, fd, argv, envp);
  if(ret < 0)
    return ret;

  /* These addresses were in the old program. */
  p->clear_child_tid = 0;
  p->fs_base         = 0;
  cpu_set_fs_base(0);
  fpu_state_init(&p->fpu);
  fpu_restore(&p->fpu);
  for(int i = 1; i < NSIG; i++)
    if(p->sig_actions[i].sa_handler != SIG_IGN)
      p->sig_actions[i] = (k_sigaction_t) {.sa_handler = SIG_DFL};

  vfs_proc_close_cloexec_fds();
  proc_vfork_wake_parent(p);
  return 0;
}
