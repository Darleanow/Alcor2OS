/**
 * @file src/kernel/sys/elf.c
 * @brief Reads the headers of ELF64 executables.
 *
 * The content stays in the file: proc.c loads each page at its first access.
 */

#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/memory_layout.h>
#include <alcor2/proc/elf.h>

static bool is_supported(const Elf64_Ehdr *ehdr)
{
  return ehdr->e_ident[EI_MAG0] == 0x7F && ehdr->e_ident[EI_MAG1] == 'E' &&
         ehdr->e_ident[EI_MAG2] == 'L' && ehdr->e_ident[EI_MAG3] == 'F' &&
         ehdr->e_ident[EI_CLASS] == ELFCLASS64 &&
         ehdr->e_ident[EI_DATA] == ELFDATA2LSB &&
         (ehdr->e_type == ET_EXEC || ehdr->e_type == ET_DYN) &&
         ehdr->e_machine == EM_X86_64 && ehdr->e_phnum > 0 &&
         ehdr->e_phentsize == sizeof(Elf64_Phdr) &&
         ehdr->e_entry < USER_STACK_BASE;
}

/** @brief Whether a segment fits in the file and below the stack. */
static bool is_valid_segment(const Elf64_Phdr *phdr, u64 file_size)
{
  return phdr->p_filesz <= phdr->p_memsz && phdr->p_vaddr != 0 &&
         phdr->p_vaddr < USER_STACK_BASE &&
         phdr->p_memsz <= USER_STACK_BASE - phdr->p_vaddr &&
         phdr->p_offset <= file_size &&
         phdr->p_filesz <= file_size - phdr->p_offset;
}

static i64 add_segments(
    elf_image_t *image, elf_info_t *info, const Elf64_Ehdr *ehdr,
    const Elf64_Phdr *phdrs
)
{
  for(u16 i = 0; i < ehdr->e_phnum; i++) {
    const Elf64_Phdr *phdr = &phdrs[i];
    if(phdr->p_type != PT_LOAD || phdr->p_memsz == 0)
      continue;
    if(image->segment_count == ELF_MAX_LOAD_SEGMENTS ||
       !is_valid_segment(phdr, image->file_size))
      return -ENOEXEC;

    image->segments[image->segment_count++] = (elf_load_segment_t) {
        .vaddr       = phdr->p_vaddr,
        .memsz       = phdr->p_memsz,
        .filesz      = phdr->p_filesz,
        .file_offset = phdr->p_offset,
        .flags       = phdr->p_flags,
    };
    if(phdr->p_offset == 0)
      info->phdr = phdr->p_vaddr + ehdr->e_phoff;
    if(phdr->p_vaddr + phdr->p_memsz > info->end)
      info->end = phdr->p_vaddr + phdr->p_memsz;
  }
  return image->segment_count ? 0 : -ENOEXEC;
}

static i64
    read_exactly(const vfs_file_ref_t *file, void *buf, u64 size, u64 offset)
{
  i64 ret = vfs_file_ref_read_at(file, buf, size, offset);
  if(ret < 0)
    return ret;
  return (u64)ret == size ? 0 : -ENOEXEC;
}

static i64 read_headers(elf_image_t *image, elf_info_t *info)
{
  Elf64_Ehdr ehdr;
  i64        ret = read_exactly(image->file, &ehdr, sizeof(ehdr), 0);
  if(ret < 0)
    return ret;
  if(!is_supported(&ehdr))
    return -ENOEXEC;

  u64         size  = (u64)ehdr.e_phnum * sizeof(Elf64_Phdr);
  Elf64_Phdr *phdrs = kmalloc(size);
  if(!phdrs)
    return -ENOMEM;
  ret = read_exactly(image->file, phdrs, size, ehdr.e_phoff);
  if(ret == 0) {
    *info = (elf_info_t) {.entry = ehdr.e_entry, .phnum = ehdr.e_phnum};
    ret   = add_segments(image, info, &ehdr, phdrs);
  }
  kfree(phdrs);
  return ret;
}

i64 elf_load(i64 fd, elf_info_t *info, elf_image_t **image_out)
{
  elf_image_t *image = kzalloc(sizeof(*image));
  if(!image)
    return -ENOMEM;
  image->refcount = 1;
  image->file     = vfs_file_ref_create(fd);

  vfs_stat_t st;
  i64        ret = vfs_file_ref_stat(image->file, &st);
  if(ret == 0 && st.type != VFS_FILE)
    ret = -EACCES;
  if(ret == 0) {
    image->mount_id  = vfs_file_ref_mount_id(image->file);
    image->ino       = st.ino;
    image->file_size = st.size;
    ret              = read_headers(image, info);
  }
  if(ret < 0) {
    elf_image_release(image);
    return ret;
  }
  *image_out = image;
  return 0;
}

void elf_image_retain(elf_image_t *image)
{
  if(image)
    image->refcount++;
}

void elf_image_release(elf_image_t *image)
{
  if(!image || --image->refcount > 0)
    return;
  vfs_file_ref_release(image->file);
  kfree(image);
}
