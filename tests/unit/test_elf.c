#include "test_common.h"
#include <alcor2/errno.h>
#include <alcor2/fs/vfs.h>
#include <alcor2/proc/elf.h>
#include <alcor2/types.h>
#include <stdlib.h>
#include <string.h>

#define CODE 0x400000

static struct
{
  Elf64_Ehdr ehdr;
  Elf64_Phdr phdr[2];
  u8         content[256];
} g_file;

static vfs_stat_t g_stat;
static i64        g_stat_ret;
static i64        g_read_ret;
static int        g_allocs;
static int        g_alloc_limit;
static int        g_open_refs;

void             *kmalloc(u64 size)
{
  if(g_allocs == g_alloc_limit)
    return NULL;
  g_allocs++;
  return malloc(size);
}

void *kzalloc(u64 size)
{
  void *p = kmalloc(size);
  return p ? memset(p, 0, size) : NULL;
}

void kfree(void *ptr)
{
  if(ptr)
    g_allocs--;
  free(ptr);
}

vfs_file_ref_t *vfs_file_ref_create(i64 fd)
{
  g_open_refs++;
  return (vfs_file_ref_t *)fd;
}

void vfs_file_ref_release(vfs_file_ref_t *)
{
  g_open_refs--;
}

i64 vfs_file_ref_stat(const vfs_file_ref_t *, vfs_stat_t *st)
{
  *st = g_stat;
  return g_stat_ret;
}

u64 vfs_file_ref_mount_id(const vfs_file_ref_t *)
{
  return 2;
}

i64 vfs_file_ref_read_at(
    const vfs_file_ref_t *, void *buf, u64 count, u64 offset
)
{
  if(g_read_ret < 0)
    return g_read_ret;
  if(offset >= g_stat.size)
    return 0;
  if(count > g_stat.size - offset)
    count = g_stat.size - offset;
  memcpy(buf, (const u8 *)&g_file + offset, count);
  return (i64)count;
}

#include "../../src/kernel/sys/elf.c"

static elf_info_t   g_info;
static elf_image_t *g_image;

static int          setup(void **)
{
  g_file.ehdr = (Elf64_Ehdr) {
      .e_ident     = {0x7F, 'E', 'L', 'F', ELFCLASS64, ELFDATA2LSB},
      .e_type      = ET_EXEC,
      .e_machine   = EM_X86_64,
      .e_entry     = CODE + 0x100,
      .e_phoff     = sizeof(Elf64_Ehdr),
      .e_phentsize = sizeof(Elf64_Phdr),
      .e_phnum     = 2,
  };
  g_file.phdr[0] = (Elf64_Phdr) {
      .p_type   = PT_LOAD,
      .p_flags  = PF_W,
      .p_vaddr  = CODE,
      .p_filesz = 0x100,
      .p_memsz  = 0x100,
  };
  g_file.phdr[1] = (Elf64_Phdr) {
      .p_type   = PT_LOAD,
      .p_flags  = PF_W,
      .p_offset = 0x100,
      .p_vaddr  = CODE + 0x1100,
      .p_filesz = 0x10,
      .p_memsz  = 0x3000,
  };
  g_stat = (vfs_stat_t) {.type = VFS_FILE, .size = sizeof(g_file), .ino = 7};
  g_stat_ret    = 0;
  g_read_ret    = 0;
  g_allocs      = 0;
  g_alloc_limit = 10;
  g_open_refs   = 0;
  g_info        = (elf_info_t) {0};
  g_image       = NULL;
  return 0;
}

static void assert_refused(i64 error)
{
  assert_int_equal(elf_load(3, &g_info, &g_image), error);
  assert_null(g_image);
  assert_int_equal(g_allocs, 0);
  assert_int_equal(g_open_refs, 0);
}

static void loads_the_segments(void **)
{
  assert_int_equal(elf_load(3, &g_info, &g_image), 0);
  assert_int_equal(g_info.entry, CODE + 0x100);
  assert_int_equal(g_info.end, CODE + 0x4100);
  assert_int_equal(g_info.phdr, CODE + sizeof(Elf64_Ehdr));
  assert_int_equal(g_info.phnum, 2);

  assert_int_equal(g_image->segment_count, 2);
  assert_int_equal(g_image->ino, 7);
  assert_int_equal(g_image->mount_id, 2);
  const elf_load_segment_t *data = &g_image->segments[1];
  assert_int_equal(data->vaddr, CODE + 0x1100);
  assert_int_equal(data->file_offset, 0x100);
  assert_int_equal(data->filesz, 0x10);
  assert_int_equal(data->memsz, 0x3000);
  assert_int_equal(data->flags, PF_W);

  elf_image_retain(g_image);
  elf_image_release(g_image);
  assert_int_equal(g_open_refs, 1);
  elf_image_release(g_image);
  assert_int_equal(g_open_refs, 0);
  assert_int_equal(g_allocs, 0);
}

static void skips_the_other_segments(void **)
{
  g_file.phdr[1].p_type = PT_LOAD + 1;
  assert_int_equal(elf_load(3, &g_info, &g_image), 0);
  assert_int_equal(g_image->segment_count, 1);
  elf_image_release(g_image);
}

static void refuses_other_formats(void **)
{
  Elf64_Ehdr good       = g_file.ehdr;
  g_file.ehdr.e_ident[0] = '#';
  assert_refused(-ENOEXEC);
  g_file.ehdr                   = good;
  g_file.ehdr.e_ident[EI_CLASS] = 1;
  assert_refused(-ENOEXEC);
  g_file.ehdr                  = good;
  g_file.ehdr.e_ident[EI_DATA] = 2;
  assert_refused(-ENOEXEC);
  g_file.ehdr        = good;
  g_file.ehdr.e_type = 1;
  assert_refused(-ENOEXEC);
  g_file.ehdr           = good;
  g_file.ehdr.e_machine = 3;
  assert_refused(-ENOEXEC);
  g_file.ehdr         = good;
  g_file.ehdr.e_entry = USER_STACK_BASE;
  assert_refused(-ENOEXEC);
}

static void refuses_bad_segments(void **)
{
  Elf64_Phdr good         = g_file.phdr[1];
  g_file.phdr[1].p_filesz = good.p_memsz + 1;
  assert_refused(-ENOEXEC);
  g_file.phdr[1]          = good;
  g_file.phdr[1].p_offset = sizeof(g_file);
  assert_refused(-ENOEXEC);
  g_file.phdr[1]         = good;
  g_file.phdr[1].p_memsz = ~0ULL;
  assert_refused(-ENOEXEC);
  g_file.phdr[1]         = good;
  g_file.phdr[1].p_vaddr = 0;
  assert_refused(-ENOEXEC);

  g_file.ehdr.e_phnum = 0;
  assert_refused(-ENOEXEC);
  g_file.ehdr.e_phnum = 1000; /* past the end of the file */
  assert_refused(-ENOEXEC);
}

static void refuses_short_files(void **)
{
  g_stat.size = 10;
  assert_refused(-ENOEXEC);
}

static void reports_errors(void **)
{
  g_read_ret = -EIO;
  assert_refused(-EIO);
  g_read_ret  = 0;
  g_stat.type = VFS_DIRECTORY;
  assert_refused(-EACCES);
  g_stat_ret = -EBADF;
  assert_refused(-EBADF);
  g_stat_ret    = 0;
  g_stat.type   = VFS_FILE;
  g_alloc_limit = 0;
  assert_refused(-ENOMEM);
  g_alloc_limit = 1;
  assert_refused(-ENOMEM);
}

int main(void)
{
  const struct CMUnitTest tests[] = {
      cmocka_unit_test_setup(loads_the_segments, setup),
      cmocka_unit_test_setup(skips_the_other_segments, setup),
      cmocka_unit_test_setup(refuses_other_formats, setup),
      cmocka_unit_test_setup(refuses_bad_segments, setup),
      cmocka_unit_test_setup(refuses_short_files, setup),
      cmocka_unit_test_setup(reports_errors, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
