/**
 * @file src/fs/ext2/inode.c
 * @brief On-disk inode read + write.
 *
 * The inode table is a packed array: group, then block, then offset.
 */

#include <alcor2/errno.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <fs/ext2/internal.h>

/* An inode can be larger on disk than ext2_inode_t. */
i64 read_inode(const ext2_volume_t *vol, u32 ino, ext2_inode_t *inode)
{
  if(ino < 1 || ino > vol->inodes_count)
    return -EINVAL;

  u32 group       = (ino - 1) / vol->inodes_per_group;
  u32 index       = (ino - 1) % vol->inodes_per_group;
  u32 inode_table = vol->groups[group].bg_inode_table;

  u32 inodes_per_block = vol->block_size / vol->inode_size;
  u32 block            = inode_table + (index / inodes_per_block);
  u32 offset           = (index % inodes_per_block) * vol->inode_size;

  u8 *buf = kmalloc(vol->block_size);
  if(!buf)
    return -ENOMEM;

  if(vol_read_block(vol, block, buf) < 0) {
    kfree(buf);
    return -EIO;
  }

  kmemcpy(inode, buf + offset, sizeof(ext2_inode_t));
  kfree(buf);
  return 0;
}

/* The block also holds other inodes: read it before writing. */
i64 write_inode(const ext2_volume_t *vol, u32 ino, const ext2_inode_t *inode)
{
  if(ino < 1 || ino > vol->inodes_count)
    return -EINVAL;

  u32 group       = (ino - 1) / vol->inodes_per_group;
  u32 index       = (ino - 1) % vol->inodes_per_group;
  u32 inode_table = vol->groups[group].bg_inode_table;

  u32 inodes_per_block = vol->block_size / vol->inode_size;
  u32 block            = inode_table + (index / inodes_per_block);
  u32 offset           = (index % inodes_per_block) * vol->inode_size;

  u8 *buf = kmalloc(vol->block_size);
  if(!buf)
    return -ENOMEM;

  if(vol_read_block(vol, block, buf) < 0) {
    kfree(buf);
    return -EIO;
  }

  kmemcpy(buf + offset, inode, sizeof(ext2_inode_t));

  if(vol_write_block(vol, block, buf) < 0) {
    kfree(buf);
    return -EIO;
  }

  for(int i = 0; i < EXT2_MAX_FILES; i++) {
    if(g_files[i].in_use && g_files[i].vol == vol &&
       g_files[i].inode_num == ino) {
      g_files[i].inode = *inode;
    }
  }

  kfree(buf);
  return 0;
}
