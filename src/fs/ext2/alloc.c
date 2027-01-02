/**
 * @file src/fs/ext2/alloc.c
 * @brief Allocation of the blocks and the inodes.
 *
 * Each group of the disk has a bitmap of both. What follows the preferred group
 * is searched when it is full, to keep related data close.
 */

#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <fs/ext2/internal.h>

static inline void bitmap_set(u8 *bitmap, u32 bit)
{
  bitmap[bit / 8] |= (u8)(1u << (bit % 8));
}

static inline void bitmap_clear(u8 *bitmap, u32 bit)
{
  bitmap[bit / 8] &= (u8) ~(1u << (bit % 8));
}

/** @brief First clear bit among @p size, or @c (u32)-1 if all are set. */
static u32 bitmap_find_clear(const u8 *bitmap, u32 size)
{
  for(u32 bit = 0; bit < size; bit += 8) {
    u8 byte = bitmap[bit / 8];
    if(byte == 0xFF)
      continue;
    bit += (u32)__builtin_ctz(~(u32)byte);
    return bit < size ? bit : (u32)-1;
  }
  return (u32)-1;
}

/** @brief Take a free bit of a bitmap. @return Its number, or -1. */
static i64 take_bit(ext2_volume_t *vol, u32 bitmap_block, u32 size)
{
  u8 *bitmap = kmalloc(vol->block_size);
  if(!bitmap)
    return -1;
  i64 taken = -1;
  if(vol_read_block(vol, bitmap_block, bitmap) >= 0) {
    u32 bit = bitmap_find_clear(bitmap, size);
    if(bit != (u32)-1) {
      bitmap_set(bitmap, bit);
      if(vol_write_block(vol, bitmap_block, bitmap) >= 0)
        taken = bit;
    }
  }
  kfree(bitmap);
  return taken;
}

static i64 release_bit(ext2_volume_t *vol, u32 bitmap_block, u32 bit)
{
  u8 *bitmap = kmalloc(vol->block_size);
  if(!bitmap)
    return -ENOMEM;
  i64 ret = -EIO;
  if(vol_read_block(vol, bitmap_block, bitmap) >= 0) {
    bitmap_clear(bitmap, bit);
    if(vol_write_block(vol, bitmap_block, bitmap) >= 0)
      ret = 0;
  }
  kfree(bitmap);
  return ret;
}

u32 alloc_block(ext2_volume_t *vol, u32 preferred_group)
{
  for(u32 i = 0; i < vol->groups_count; i++) {
    u32                group = (preferred_group + i) % vol->groups_count;
    ext2_group_desc_t *gd    = &vol->groups[group];
    if(gd->bg_free_blocks_count == 0)
      continue;
    i64 bit = take_bit(vol, gd->bg_block_bitmap, vol->blocks_per_group);
    if(bit < 0)
      continue;
    gd->bg_free_blocks_count--;
    vol->sb.s_free_blocks_count--;
    return group * vol->blocks_per_group + (u32)bit + vol->first_data_block;
  }
  return 0;
}

i64 free_block(ext2_volume_t *vol, u32 block)
{
  if(block < vol->first_data_block || block >= vol->blocks_count)
    return -EINVAL;
  u32                index = block - vol->first_data_block;
  ext2_group_desc_t *gd    = &vol->groups[index / vol->blocks_per_group];
  i64                ret =
      release_bit(vol, gd->bg_block_bitmap, index % vol->blocks_per_group);
  if(ret < 0)
    return ret;
  gd->bg_free_blocks_count++;
  vol->sb.s_free_blocks_count++;
  return 0;
}

u32 alloc_inode(ext2_volume_t *vol, u32 preferred_group, bool is_dir)
{
  for(u32 i = 0; i < vol->groups_count; i++) {
    u32                group = (preferred_group + i) % vol->groups_count;
    ext2_group_desc_t *gd    = &vol->groups[group];
    if(gd->bg_free_inodes_count == 0)
      continue;
    i64 bit = take_bit(vol, gd->bg_inode_bitmap, vol->inodes_per_group);
    if(bit < 0)
      continue;
    gd->bg_free_inodes_count--;
    vol->sb.s_free_inodes_count--;
    if(is_dir)
      gd->bg_used_dirs_count++;
    return group * vol->inodes_per_group + (u32)bit + 1;
  }
  return 0;
}

i64 free_inode(ext2_volume_t *vol, u32 ino, bool is_dir)
{
  if(ino < 1 || ino > vol->inodes_count)
    return -EINVAL;

  /* A remaining link count would make it look lost to e2fsck. */
  const ext2_inode_t empty = {0};
  if(write_inode(vol, ino, &empty) < 0)
    return -EIO;

  u32                index = ino - 1;
  ext2_group_desc_t *gd    = &vol->groups[index / vol->inodes_per_group];
  i64                ret =
      release_bit(vol, gd->bg_inode_bitmap, index % vol->inodes_per_group);
  if(ret < 0)
    return ret;
  gd->bg_free_inodes_count++;
  vol->sb.s_free_inodes_count++;
  if(is_dir && gd->bg_used_dirs_count > 0)
    gd->bg_used_dirs_count--;
  return 0;
}
