/**
 * @file include/alcor2/proc/elf.h
 * @brief ELF64 format definitions and loader.
 *
 * Structures and constants for parsing/loading ELF64 executables.
 * Reference: System V ABI AMD64 Architecture Processor Supplement.
 */

#ifndef ALCOR2_ELF_H
#define ALCOR2_ELF_H

#include <alcor2/types.h>

typedef struct vfs_file_ref vfs_file_ref_t;

#define ELF_MAX_LOAD_SEGMENTS 64

typedef struct
{
  u64 vaddr;
  u64 memsz;
  u64 filesz;
  u64 file_offset;
  u32 flags;
} elf_load_segment_t;

typedef struct elf_image
{
  vfs_file_ref_t    *file;
  u64                mount_id;
  u64                ino;
  u64                file_size;
  u32                refcount;
  u16                segment_count;
  elf_load_segment_t segments[ELF_MAX_LOAD_SEGMENTS];
} elf_image_t;

/** @name e_ident array indices
 * @{ */
#define EI_MAG0   0
#define EI_MAG1   1
#define EI_MAG2   2
#define EI_MAG3   3
#define EI_CLASS  4
#define EI_DATA   5
#define EI_NIDENT 16
/** @} */

/** @name EI_CLASS values
 * @{ */
#define ELFCLASS64 2
/** @} */

/** @name EI_DATA values
 * @{ */
#define ELFDATA2LSB 1
/** @} */

/** @name e_type values
 * @{ */
#define ET_EXEC 2
#define ET_DYN  3
/** @} */

/** @name e_machine values
 * @{ */
#define EM_X86_64 62
/** @} */

/** @brief Type of the program headers that describe memory. */
#define PT_LOAD 1

/** @brief Flag of the segments that can be written. */
#define PF_W 0x2

/**
 * @brief ELF64 file header.
 */
typedef struct
{
  u8  e_ident[EI_NIDENT]; /**< ELF identification. */
  u16 e_type;             /**< Object file type. */
  u16 e_machine;          /**< Machine type. */
  u32 e_version;          /**< Object file version. */
  u64 e_entry;            /**< Entry point address. */
  u64 e_phoff;            /**< Program header offset. */
  u64 e_shoff;            /**< Section header offset. */
  u32 e_flags;            /**< Processor-specific flags. */
  u16 e_ehsize;           /**< ELF header size. */
  u16 e_phentsize;        /**< Program header entry size. */
  u16 e_phnum;            /**< Number of program headers. */
  u16 e_shentsize;        /**< Section header entry size. */
  u16 e_shnum;            /**< Number of section headers. */
  u16 e_shstrndx;         /**< Section name string table index. */
} __attribute__((packed)) Elf64_Ehdr;

/**
 * @brief ELF64 program header.
 */
typedef struct
{
  u32 p_type;   /**< Segment type. */
  u32 p_flags;  /**< Segment flags. */
  u64 p_offset; /**< Offset in file. */
  u64 p_vaddr;  /**< Virtual address in memory. */
  u64 p_paddr;  /**< Physical address (unused on x86_64). */
  u64 p_filesz; /**< Size in file. */
  u64 p_memsz;  /**< Size in memory. */
  u64 p_align;  /**< Alignment. */
} __attribute__((packed)) Elf64_Phdr;

/** @brief What the startup of a program needs to know about its file. */
typedef struct
{
  u64 entry; /**< Entry point address. */
  u64 end;   /**< End of the highest segment. */
  u64 phdr;  /**< Address of the program headers (AT_PHDR), 0 if not mapped. */
  u16 phnum; /**< Number of program headers (AT_PHNUM). */
} elf_info_t;

/**
 * @brief Check the executable open as @p fd and read its segments.
 *
 * Maps nothing. The image keeps the file open until its last
 * @ref elf_image_release.
 *
 * @return 0, @c -ENOEXEC if the file cannot run, or another negative errno.
 */
i64  elf_load(i64 fd, elf_info_t *info, elf_image_t **image_out);

void elf_image_retain(elf_image_t *image);
void elf_image_release(elf_image_t *image);

#endif
