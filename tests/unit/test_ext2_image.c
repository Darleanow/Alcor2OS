/* The whole ext2 driver on a real volume: made by mke2fs, checked by e2fsck. */

#include "test_common.h"
#include <alcor2/drivers/console.h>

#include <alcor2/errno.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fs/ext2/internal.h>

#define IMAGE_SIZE (16 * 1024 * 1024)
#define BIG_SIZE   (6 * 1024 * 1024)

static u8             g_disk[IMAGE_SIZE];
static u8             g_data[BIG_SIZE];
static ext2_volume_t *g_vol;
static int            g_fail_in; /* the Nth allocation or disk access fails */

i64                   vfs_register_fs(const fs_type_t *type)
{
  (void)type;
  return 0;
}

static bool should_fail(void)
{
  return g_fail_in > 0 && --g_fail_in == 0;
}

void *kmalloc(u64 size)
{
  return should_fail() ? NULL : malloc(size);
}

void *kzalloc(u64 size)
{
  return should_fail() ? NULL : calloc(1, size);
}

void kfree(void *ptr)
{
  free(ptr);
}

void console_print(const char *s)
{
  (void)s;
}

void console_printf(const char *fmt, ...)
{
  (void)fmt;
}

static i64 disk_read(void *ctx, u64 lba, u32 count, void *buf)
{
  (void)ctx;
  if(should_fail())
    return -EIO;
  assert_true((lba + count) * 512 <= IMAGE_SIZE);
  memcpy(buf, g_disk + lba * 512, (size_t)count * 512);
  return (i64)count * 512;
}

static i64 disk_write(void *ctx, u64 lba, u32 count, const void *buf)
{
  (void)ctx;
  if(should_fail())
    return -EIO;
  assert_true((lba + count) * 512 <= IMAGE_SIZE);
  memcpy(g_disk + lba * 512, buf, (size_t)count * 512);
  return (i64)count * 512;
}

static const blockdev_t g_dev = {.read = disk_read, .write = disk_write};

/* Run a command on a temporary file that holds the disk. */
static int disk_command(const char *command)
{
  char path[] = "/tmp/alcor2-ext2-XXXXXX";
  int  fd     = mkstemp(path);
  assert_true(fd >= 0);
  FILE *f = fdopen(fd, "r+");
  assert_int_equal(fwrite(g_disk, 1, IMAGE_SIZE, f), IMAGE_SIZE);
  fflush(f);
  char line[256];
  snprintf(line, sizeof(line), "PATH=$PATH:/usr/sbin:/sbin %s %s", command, path);
  int status = system(line);
  rewind(f);
  assert_int_equal(fread(g_disk, 1, IMAGE_SIZE, f), IMAGE_SIZE);
  fclose(f);
  remove(path);
  return status;
}

static void forget_mounts(void)
{
  memset(g_volumes, 0, sizeof(ext2_volume_t) * EXT2_MAX_VOLUMES);
  memset(g_files, 0, sizeof(ext2_file_t) * EXT2_MAX_FILES);
}

static void make_disk(const char *options)
{
  char command[128];
  memset(g_disk, 0, IMAGE_SIZE);
  snprintf(command, sizeof(command), "mke2fs -q -F %s", options);
  assert_int_equal(disk_command(command), 0);
  forget_mounts();
}

static int setup(void **state)
{
  (void)state;
  for(size_t i = 0; i < BIG_SIZE; i++)
    g_data[i] = (u8)(i * 31 + i / 251);
  static u8 fresh[IMAGE_SIZE];
  if(!fresh[1024]) {
    make_disk("-t ext2 -b 1024");
    memcpy(fresh, g_disk, IMAGE_SIZE);
  }
  memcpy(g_disk, fresh, IMAGE_SIZE);
  forget_mounts();
  g_vol = ext2_mount(&g_dev, 0);
  assert_non_null(g_vol);
  return 0;
}

static int check_disk(void **state)
{
  (void)state;
  if(g_vol)
    ext2_unmount(g_vol);
  return disk_command("e2fsck -fn >/tmp/alcor2-e2fsck.log 2>&1");
}

/* Like open() with O_CREAT. */
static ext2_file_t *create_file(const char *path)
{
  i64 ret = ext2_create(g_vol, path);
  return ret == 0 || ret == -EEXIST ? ext2_open(g_vol, path) : NULL;
}

static void write_file(const char *path, const void *data, u64 size)
{
  ext2_file_t *f = create_file(path);
  assert_non_null(f);
  assert_int_equal(ext2_truncate(f, 0), 0);
  assert_int_equal(ext2_write(f, data, size, 0), size);
  ext2_close(f);
}

static void expect_file(const char *path, const void *data, u64 size)
{
  ext2_file_t *f = ext2_open(g_vol, path);
  assert_non_null(f);
  assert_int_equal(f->inode.i_size, size);
  u8 *buf = malloc(size + 1);
  assert_int_equal(ext2_read(f, buf, size + 1, 0), size);
  assert_memory_equal(buf, data, size);
  free(buf);
  ext2_close(f);
}

/* No symlink call in the kernel yet: turn a new file into one. */
static void make_symlink(const char *path, const char *target)
{
  size_t       len = strlen(target);
  ext2_file_t *f   = create_file(path);
  assert_non_null(f);
  if(len >= 60)
    assert_int_equal(ext2_write(f, target, len, 0), len);
  else
    memcpy(f->inode.i_block, target, len);
  f->inode.i_mode = EXT2_S_IFLNK | 0777;
  f->inode.i_size = (u32)len;
  f->dirty        = true;
  ext2_close(f);

  char         parent[VFS_PATH_MAX], name[EXT2_NAME_MAX + 1];
  u32          ino, dir_ino;
  ext2_inode_t inode, dir;
  path_split(path, parent, name);
  assert_int_equal(resolve_link(g_vol, path, &ino, &inode), 0);
  assert_int_equal(resolve_path(g_vol, parent, &dir_ino, &dir), 0);
  assert_int_equal(dir_remove_entry(g_vol, &dir, name), 0);
  assert_int_equal(
      dir_add_entry(g_vol, dir_ino, &dir, name, ino, EXT2_FT_SYMLINK), 0
  );
}

static void small_and_large_files(void **state)
{
  (void)state;
  write_file("/small", "hello", 5);
  expect_file("/small", "hello", 5);
  write_file("/big", g_data, BIG_SIZE); /* reaches the double indirect blocks */
  expect_file("/big", g_data, BIG_SIZE);
  write_file("/big", g_data + 7, 3000);
  expect_file("/big", g_data + 7, 3000);
}

static void unaligned_access(void **state)
{
  (void)state;
  ext2_file_t *f    = create_file("/f");
  u64          size = 700 * 1024;
  for(u64 off = 0; off < size;) {
    u64 n = 1 + (off * 7) % 5003;
    if(n > size - off)
      n = size - off;
    assert_int_equal(ext2_write(f, g_data + off, n, off), n);
    off += n;
  }
  u8 *buf = malloc(size);
  for(u64 off = 0; off < size;) {
    u64 n = 1 + (off * 13) % 90001;
    i64 r = ext2_read(f, buf + off, n, off);
    assert_true(r > 0);
    off += (u64)r;
  }
  assert_memory_equal(buf, g_data, size);
  free(buf);
  ext2_close(f);
}

static void holes_read_as_zeros(void **state)
{
  (void)state;
  ext2_file_t *f = create_file("/sparse");
  assert_int_equal(ext2_write(f, "end", 3, 2000000), 3);
  u8 buf[64] = {1};
  assert_int_equal(ext2_read(f, buf, 64, 1000000), 64);
  for(int i = 0; i < 64; i++)
    assert_int_equal(buf[i], 0);
  assert_int_equal(ext2_read(f, buf, 64, 2000000), 3);
  assert_memory_equal(buf, "end", 3);
  ext2_close(f);
}

static void truncate_frees_and_clears(void **state)
{
  (void)state;
  write_file("/f", g_data, BIG_SIZE);
  u32          free_before = g_vol->sb.s_free_blocks_count;
  ext2_file_t *f           = ext2_open(g_vol, "/f");
  const u32    sizes[]     = {5000001, 900000, 300000, 12 * 1024, 5001, 1};
  for(size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); i++) {
    u32 previous = f->inode.i_size;
    assert_int_equal(ext2_truncate(f, sizes[i]), 0);
    assert_true(g_vol->sb.s_free_blocks_count > free_before);
    free_before = g_vol->sb.s_free_blocks_count;
    assert_int_equal(ext2_truncate(f, previous), 0);
    u8 *buf = malloc(previous);
    assert_int_equal(ext2_read(f, buf, previous, 0), previous);
    assert_memory_equal(buf, g_data, sizes[i]);
    for(u32 b = sizes[i]; b < previous; b++)
      assert_int_equal(buf[b], 0);
    free(buf);
    assert_int_equal(ext2_truncate(f, sizes[i]), 0);
  }
  ext2_close(f);
}

static void unlink_gives_the_space_back(void **state)
{
  (void)state;
  write_file("/warm", "x", 1); /* the directory may grow once */
  u32 blocks = g_vol->sb.s_free_blocks_count;
  u32 inodes = g_vol->sb.s_free_inodes_count;
  write_file("/f", g_data, BIG_SIZE);
  assert_int_equal(ext2_unlink(g_vol, "/f"), 0);
  assert_null(ext2_open(g_vol, "/f"));
  assert_int_equal(g_vol->sb.s_free_blocks_count, blocks);
  assert_int_equal(g_vol->sb.s_free_inodes_count, inodes);
}

static void unlinked_file_lives_until_closed(void **state)
{
  (void)state;
  write_file("/f", g_data, 50000);
  u32          blocks = g_vol->sb.s_free_blocks_count;
  ext2_file_t *f      = ext2_open(g_vol, "/f");
  assert_int_equal(ext2_unlink(g_vol, "/f"), 0);
  write_file("/other", g_data + 1, 50000);
  u8 buf[1000];
  assert_int_equal(ext2_read(f, buf, 1000, 40000), 1000);
  assert_memory_equal(buf, g_data + 40000, 1000);
  ext2_close(f);
  assert_int_equal(g_vol->sb.s_free_blocks_count, blocks);
}

static void directories(void **state)
{
  (void)state;
  char path[64];
  assert_int_equal(ext2_mkdir(g_vol, "/d"), 0);
  assert_int_equal(ext2_mkdir(g_vol, "/d"), -EEXIST);
  assert_int_equal(ext2_mkdir(g_vol, "/none/x"), -ENOENT);
  for(int i = 0; i < 300; i++) {
    snprintf(path, sizeof(path), "/d/a-rather-long-file-name-%d", i);
    write_file(path, path, strlen(path));
  }
  assert_int_equal(ext2_rmdir(g_vol, "/d"), -ENOTEMPTY);

  ext2_file_t *dir   = ext2_open(g_vol, "/d");
  int          count = 0;
  ext2_entry_t entry;
  while(ext2_readdir(dir, (u64)count, &entry) == 1)
    count++;
  assert_int_equal(count, 302);
  assert_int_equal(ext2_readdir(dir, 0, &entry), 1); /* rewind */
  assert_string_equal(entry.name, ".");
  ext2_close(dir);

  for(int i = 0; i < 300; i++) {
    snprintf(path, sizeof(path), "/d/a-rather-long-file-name-%d", (i * 7) % 300);
    expect_file(path, path, strlen(path));
    assert_int_equal(ext2_unlink(g_vol, path), 0);
  }
  assert_int_equal(ext2_rmdir(g_vol, "/d"), 0);
  assert_int_equal(ext2_rmdir(g_vol, "/d"), -ENOENT);
}

/* rm -r removes the entries while it lists them, and misses none */
static void removal_during_a_listing(void **state)
{
  (void)state;
  char path[300];
  ext2_mkdir(g_vol, "/d");
  for(int i = 0; i < 200; i++) {
    snprintf(path, sizeof(path), "/d/file-%d", i);
    write_file(path, "a", 1);
  }
  ext2_file_t *dir = ext2_open(g_vol, "/d");
  ext2_entry_t entry;
  for(u64 i = 0; ext2_readdir(dir, i, &entry) == 1; i++) {
    if(entry.name[0] == '.')
      continue;
    snprintf(path, sizeof(path), "/d/%s", entry.name);
    assert_int_equal(ext2_unlink(g_vol, path), 0);
  }
  ext2_close(dir);
  assert_int_equal(ext2_rmdir(g_vol, "/d"), 0);
}

static void longest_name(void **state)
{
  (void)state;
  char path[258] = "/", entry_name[256];
  memset(path + 1, 'n', 254);
  write_file(path, "a", 1);
  ext2_entry_t entry;
  ext2_file_t *dir = ext2_open(g_vol, "/");
  for(u64 i = 0; ext2_readdir(dir, i, &entry) == 1; i++)
    strcpy(entry_name, entry.name);
  ext2_close(dir);
  assert_string_equal(entry_name, path + 1);
  path[255] = 'm';
  assert_int_equal(ext2_create(g_vol, path), -ENAMETOOLONG); /* longer than VFS_PATH_MAX */
}

static void symlinks(void **state)
{
  (void)state;
  u32          ino;
  ext2_inode_t inode;
  char         buf[VFS_PATH_MAX], path[32], target[32];

  ext2_mkdir(g_vol, "/dir");
  write_file("/dir/file", "data", 4);
  make_symlink("/dir/relative", "file");
  make_symlink("/absolute", "/dir");
  expect_file("/dir/relative", "data", 4);
  expect_file("/absolute/relative", "data", 4);
  assert_int_equal(ext2_readlink(g_vol, "/absolute", buf, sizeof(buf)), 4);
  assert_memory_equal(buf, "/dir", 4);

  /* A chain as long as allowed, then a loop. */
  make_symlink("/l0", "dir/file");
  for(int i = 1; i < 8; i++) {
    snprintf(path, sizeof(path), "/l%d", i);
    snprintf(target, sizeof(target), "l%d", i - 1);
    make_symlink(path, target);
  }
  expect_file("/l7", "data", 4);
  make_symlink("/loop", "loop");
  assert_int_equal(resolve_path(g_vol, "/loop", &ino, &inode), -ELOOP);

  /* The rest of the path must fit too. */
  char long_target[201];
  memset(long_target, '/', 200);
  long_target[200] = '\0';
  make_symlink("/long", long_target);
  memset(buf, 'x', 100);
  memcpy(buf, "/long/", 6);
  buf[100] = '\0';
  assert_int_equal(resolve_path(g_vol, buf, &ino, &inode), -ENAMETOOLONG);

  /* Removing a link leaves its target alone. */
  const char *const links[] = {"/dir/relative", "/absolute", "/long", "/loop"};
  for(int i = 0; i < 4; i++)
    assert_int_equal(ext2_unlink(g_vol, links[i]), 0);
  for(int i = 0; i < 8; i++) {
    snprintf(path, sizeof(path), "/l%d", i);
    assert_int_equal(ext2_unlink(g_vol, path), 0);
  }
  expect_file("/dir/file", "data", 4);
}

static void create_errors(void **state)
{
  (void)state;
  write_file("/f", "x", 1);
  make_symlink("/dangling", "/missing");
  assert_int_equal(ext2_create(g_vol, "/f"), -EEXIST);
  assert_int_equal(ext2_create(g_vol, "/dangling"), -EEXIST);
  assert_int_equal(ext2_create(g_vol, "/f/x"), -ENOTDIR);
  assert_int_equal(ext2_create(g_vol, "/missing/x"), -ENOENT);
}

static void full_disk(void **state)
{
  (void)state;
  char path[16];
  i64  ret = 0;
  for(int i = 0; i < 4 && ret >= 0; i++) {
    snprintf(path, sizeof(path), "/f%d", i);
    ext2_file_t *f = create_file(path);
    assert_non_null(f);
    for(u64 off = 0; off < BIG_SIZE && ret >= 0; off += 65536)
      ret = ext2_write(f, g_data + off, 65536, off);
    ext2_close(f);
  }
  assert_int_equal(ret, -ENOSPC);
  assert_int_equal(ext2_unlink(g_vol, "/f0"), 0);
  write_file("/again", g_data, 100000);
  expect_file("/again", g_data, 100000);
}

/* Fail every access in turn. Data can be lost, but errors are reported and
 * the other files stay intact. */
static void errors_are_reported(void **state)
{
  (void)state;
  static u8 before[2 * 1024 * 1024]; /* more than this test writes to */
  write_file("/safe", g_data, 30000);
  flush_metadata(g_vol);
  memcpy(before, g_disk, sizeof(before));
  bool failed = true;
  for(int n = 1; failed; n++) {
    bool ok     = true;
    g_fail_in   = n;
    ok          = ext2_mkdir(g_vol, "/d") == 0 && ok;
    ext2_file_t *f = create_file("/d/f");
    ok             = f && ok;
    if(f) {
      u8 buf[3000];
      ok = ext2_write(f, g_data, 20000, 0) == 20000 && ok;
      ok = ext2_read(f, buf, 3000, 15000) == 3000 && ok;
      ok = ext2_truncate(f, 13000) == 0 && ok;
      ext2_close(f);
    }
    ok     = ext2_unlink(g_vol, "/d/f") == 0 && ok;
    ok     = ext2_rmdir(g_vol, "/d") == 0 && ok;
    failed = g_fail_in == 0;
    if(!failed)
      assert_true(ok);
    g_fail_in = 0;
    expect_file("/safe", g_data, 30000);
    memcpy(g_disk, before, sizeof(before));
    forget_mounts();
    g_vol = ext2_mount(&g_dev, 0);
    assert_non_null(g_vol);
  }
}

static void broken_directory_entries(void **state)
{
  (void)state;
  u32          ino;
  ext2_inode_t root;
  u8           block[1024];
  write_file("/f", "x", 1);
  assert_int_equal(resolve_path(g_vol, "/", &ino, &root), 0);
  vol_read_block(g_vol, root.i_block[0], block);
  ext2_dirent_t *de = (ext2_dirent_t *)block;
  const u16      bad_lengths[] = {0, 1, 7, 13, 1028, 65532};
  for(size_t i = 0; i < sizeof(bad_lengths) / sizeof(*bad_lengths); i++) {
    de->rec_len = bad_lengths[i];
    vol_write_block(g_vol, root.i_block[0], block);
    ext2_entry_t entry;
    ext2_file_t *dir = ext2_open(g_vol, "/");
    assert_int_equal(ext2_readdir(dir, 50, &entry), 0);
    ext2_close(dir);
    assert_null(ext2_open(g_vol, "/f"));
  }
}

static void only_ext2_is_mounted(void **state)
{
  (void)state;
  const char *const refused[] = {"-t ext4", "-t ext2 -r 0", "-t ext2 -b 1024 -O extents"};
  for(size_t i = 0; i < sizeof(refused) / sizeof(*refused); i++) {
    make_disk(refused[i]);
    assert_null(ext2_mount(&g_dev, 0));
  }
  const char *const accepted[] = {"-t ext2 -b 2048", "-t ext3", "-t ext2 -b 4096 -I 256"};
  for(size_t i = 0; i < sizeof(accepted) / sizeof(*accepted); i++) {
    make_disk(accepted[i]);
    g_vol = ext2_mount(&g_dev, 0);
    assert_non_null(g_vol);
    write_file("/big", g_data, BIG_SIZE);
    expect_file("/big", g_data, BIG_SIZE);
    assert_int_equal(check_disk(NULL), 0);
  }
  g_vol = NULL;
}

int main(void)
{
#define TEST(f) cmocka_unit_test_setup_teardown(f, setup, check_disk)
  const struct CMUnitTest tests[] = {
      TEST(small_and_large_files),
      TEST(unaligned_access),
      TEST(holes_read_as_zeros),
      TEST(truncate_frees_and_clears),
      TEST(unlink_gives_the_space_back),
      TEST(unlinked_file_lives_until_closed),
      TEST(directories),
      TEST(removal_during_a_listing),
      TEST(longest_name),
      TEST(symlinks),
      TEST(create_errors),
      TEST(full_disk),
      TEST(errors_are_reported),
      cmocka_unit_test_setup(broken_directory_entries, setup),
      cmocka_unit_test_setup(only_ext2_is_mounted, setup),
  };
  return cmocka_run_group_tests(tests, NULL, NULL);
}
