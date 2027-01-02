/**
 * @file src/fs/ext2/super.c
 * @brief Block-level I/O, superblock + GDT writeback, volume bring-up.
 *
 * Owns the per-volume state (@ref g_volumes) and the default device pointer
 * (@ref g_default_dev), plus the low-level block read/write primitives every
 * other ext2 module routes through.
 */

#include <alcor2/drivers/console.h>
#include <alcor2/errno.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <fs/ext2/internal.h>

/** @brief Mounted-volume pool. Sized at @ref EXT2_MAX_VOLUMES to cap the
 * static superblock + GDT footprint. */
ext2_volume_t g_volumes[EXT2_MAX_VOLUMES];

/** @brief First-registered block device; used by @c mount("ext2") when no
 * source path is supplied. */
const blockdev_t *g_default_dev;

/**
 * @brief Sector offset (from the partition start) where the superblock
 *        begins.
 *
 * ext2 places the superblock at byte 1024 of the volume; with 512-byte
 * sectors that's sector 2.
 */
#define EXT2_SB_SECTOR_OFFSET 2u

/**
 * @brief Sectors spanned by the on-disk superblock (1024 bytes / 512).
 */
#define EXT2_SB_SECTOR_COUNT 2u

i64 vol_read_block(const ext2_volume_t *vol, u32 block, void *buf)
{
  const u32 sectors_per_block = vol->block_size / EXT2_SECTOR_SIZE;
  const u32 sector            = block * sectors_per_block;
  return vol_read_sectors(vol, sector, sectors_per_block, buf);
}

i64 vol_write_block(const ext2_volume_t *vol, u32 block, const void *buf)
{
  const u32 sectors_per_block = vol->block_size / EXT2_SECTOR_SIZE;
  const u32 sector            = block * sectors_per_block;
  return vol_write_sectors(vol, sector, sectors_per_block, buf);
}

/**
 * @brief Persist the in-memory superblock back to disk.
 *
 * Read-modify-write because the superblock lives inside a 1 KiB block that
 * may have other bytes we don't model; reading first preserves those.
 *
 * @param vol  Volume with the mutated @c vol->sb.
 * @return 0 on success, negative errno on I/O failure.
 */
static i64 write_superblock(ext2_volume_t *vol)
{
  u8 buf[EXT2_MIN_BLOCK_SIZE];
  if(vol_read_sectors(vol, EXT2_SB_SECTOR_OFFSET, EXT2_SB_SECTOR_COUNT, buf) <
     0)
    return -EIO;
  kmemcpy(buf, &vol->sb, sizeof(ext2_superblock_t));
  if(vol_write_sectors(vol, EXT2_SB_SECTOR_OFFSET, EXT2_SB_SECTOR_COUNT, buf) <
     0)
    return -EIO;
  return 0;
}

/**
 * @brief Persist the group descriptor table back to disk.
 *
 * Walks block-by-block to only need one block of scratch memory.
 *
 * @param vol  Volume with the mutated @c vol->groups.
 * @return 0 on success, negative errno on I/O failure or OOM.
 */
static i64 write_group_descriptors(ext2_volume_t *vol)
{
  u32 gdt_block     = vol->first_data_block + 1;
  u32 gdt_size      = vol->groups_count * sizeof(ext2_group_desc_t);
  u32 blocks_needed = (gdt_size + vol->block_size - 1) / vol->block_size;

  u8 *buf = kmalloc(vol->block_size);
  if(!buf)
    return -ENOMEM;

  u32 groups_per_block = vol->block_size / sizeof(ext2_group_desc_t);

  for(u32 b = 0; b < blocks_needed; b++) {
    kzero(buf, vol->block_size);
    u32 start_group = b * groups_per_block;
    u32 count       = vol->groups_count - start_group;
    if(count > groups_per_block)
      count = groups_per_block;

    kmemcpy(buf, &vol->groups[start_group], count * sizeof(ext2_group_desc_t));

    if(vol_write_block(vol, gdt_block + b, buf) < 0) {
      kfree(buf);
      return -EIO;
    }
  }

  kfree(buf);
  return 0;
}

i64 flush_metadata(ext2_volume_t *vol)
{
  i64 ret = write_superblock(vol);
  if(ret < 0)
    return ret;
  return write_group_descriptors(vol);
}

void ext2_init(const blockdev_t *dev)
{
  g_default_dev = dev;
  kzero(g_volumes, sizeof(g_volumes));
  kzero(g_files, sizeof(g_files));
  vfs_register_fs(&g_ext2_fstype);
}

/**
 * @brief Claim the first free slot in @ref g_volumes.
 *
 * @return Slot pointer, or NULL when the pool is full.
 */
static ext2_volume_t *claim_free_volume_slot(void)
{
  for(int i = 0; i < EXT2_MAX_VOLUMES; i++) {
    if(!g_volumes[i].mounted)
      return &g_volumes[i];
  }
  return NULL;
}

/**
 * @brief Read the on-disk superblock and validate its magic.
 *
 * Goes via the raw @c dev->read because the volume isn't bootstrapped yet
 * - @ref vol_read_sectors needs a populated @c vol.
 *
 * @param dev            Block device.
 * @param partition_lba  Sector offset of the partition start.
 * @param sb_buf         Output buffer (@c EXT2_MIN_BLOCK_SIZE bytes).
 * @return 0 on success, -EIO on read failure, -EINVAL on bad magic.
 */
static i64 read_partition_superblock(
    const blockdev_t *dev, u32 partition_lba, u8 *sb_buf
)
{
  if(dev->read(
         dev->ctx, partition_lba + EXT2_SB_SECTOR_OFFSET, EXT2_SB_SECTOR_COUNT,
         sb_buf
     ) < 0)
    return -EIO;
  const ext2_superblock_t *sb = (const ext2_superblock_t *)sb_buf;
  return (sb->s_magic == EXT2_MAGIC) ? 0 : -EINVAL;
}

/**
 * @brief Whether the driver can write this volume without damaging it.
 *
 * ext4 shares the magic number, its features tell it apart. An ext3 volume that
 * was unmounted properly is also a valid ext2 one.
 */
static bool superblock_supported(const ext2_superblock_t *sb)
{
  if(sb->s_rev_level < 1 || sb->s_feature_incompat != EXT2_INCOMPAT_FILETYPE ||
     (sb->s_feature_ro_compat & ~EXT2_RO_COMPAT_SUPPORTED))
    return false;

  u32 inode_size = sb->s_inode_size;
  if(sb->s_log_block_size > 2)
    return false;
  u32 block_size = EXT2_MIN_BLOCK_SIZE << sb->s_log_block_size;
  return inode_size >= sizeof(ext2_inode_t) && inode_size <= block_size &&
         (inode_size & (inode_size - 1)) == 0 && sb->s_blocks_per_group > 0 &&
         sb->s_blocks_per_group <= block_size * 8 &&
         sb->s_inodes_per_group > 0 && sb->s_inodes_per_group <= block_size * 8;
}

/**
 * @brief Populate @p vol's cached fields from the on-disk superblock.
 *
 * Caches the derived counts (block size, inode size, group count).
 *
 * @param vol            Volume to populate.
 * @param dev            Underlying block device.
 * @param partition_lba  Partition start.
 * @param sb             Source superblock.
 */
static void populate_volume_from_sb(
    ext2_volume_t *vol, const blockdev_t *dev, u32 partition_lba,
    const ext2_superblock_t *sb
)
{
  vol->dev              = dev;
  vol->partition_lba    = partition_lba;
  vol->block_size       = EXT2_MIN_BLOCK_SIZE << sb->s_log_block_size;
  vol->blocks_per_group = sb->s_blocks_per_group;
  vol->inodes_per_group = sb->s_inodes_per_group;
  vol->inode_size       = sb->s_inode_size;
  vol->inodes_count     = sb->s_inodes_count;
  vol->blocks_count     = sb->s_blocks_count;
  vol->first_data_block = sb->s_first_data_block;
  vol->groups_count     = (sb->s_blocks_count + sb->s_blocks_per_group - 1) /
                      sb->s_blocks_per_group;
  kmemcpy(&vol->sb, sb, sizeof(*sb));
}

/**
 * @brief Allocate @p vol->groups and fill it from disk.
 *
 * Uses a temporary contiguous buffer to absorb the multi-block read, then
 * copies into the typed @c groups array.
 *
 * @param vol  Volume (already populated by @ref populate_volume_from_sb).
 * @return 0 on success, -ENOMEM / -EIO otherwise; on failure @c vol->groups
 *         is freed and left NULL.
 */
static i64 load_group_descriptors(ext2_volume_t *vol)
{
  u32 gdt_block  = vol->first_data_block + 1;
  u32 gdt_size   = vol->groups_count * sizeof(ext2_group_desc_t);
  u32 gdt_blocks = (gdt_size + vol->block_size - 1) / vol->block_size;

  vol->groups = kmalloc((u64)vol->groups_count * sizeof(ext2_group_desc_t));
  if(!vol->groups)
    return -ENOMEM;

  u8 *gdt_buf = kmalloc((u64)gdt_blocks * vol->block_size);
  if(!gdt_buf) {
    kfree(vol->groups);
    vol->groups = NULL;
    return -ENOMEM;
  }

  for(u32 b = 0; b < gdt_blocks; b++) {
    if(vol_read_block(vol, gdt_block + b, gdt_buf + (u64)b * vol->block_size) <
       0) {
      kfree(gdt_buf);
      kfree(vol->groups);
      vol->groups = NULL;
      return -EIO;
    }
  }

  kmemcpy(vol->groups, gdt_buf, vol->groups_count * sizeof(ext2_group_desc_t));
  kfree(gdt_buf);
  return 0;
}

ext2_volume_t *ext2_mount(const blockdev_t *dev, u32 partition_lba)
{
  ext2_volume_t *vol = claim_free_volume_slot();
  if(!vol) {
    console_print("[EXT2] No free volume slots\n");
    return NULL;
  }

  u8  sb_buf[EXT2_MIN_BLOCK_SIZE];
  i64 ret = read_partition_superblock(dev, partition_lba, sb_buf);
  if(ret < 0) {
    console_print(
        ret == -EIO ? "[EXT2] Failed to read superblock\n"
                    : "[EXT2] Invalid magic number\n"
    );
    return NULL;
  }

  if(!superblock_supported((const ext2_superblock_t *)sb_buf)) {
    console_print("[EXT2] Unsupported features, is it ext4?\n");
    return NULL;
  }

  populate_volume_from_sb(
      vol, dev, partition_lba, (const ext2_superblock_t *)sb_buf
  );

  if(load_group_descriptors(vol) < 0) {
    console_print("[EXT2] Failed to load group descriptors\n");
    return NULL;
  }

  vol->mounted = true;
  console_printf(
      "[EXT2] Mounted: %u blocks, %u inodes, %u block size\n",
      vol->blocks_count, vol->inodes_count, vol->block_size
  );
  return vol;
}

void ext2_unmount(ext2_volume_t *vol)
{
  if(!vol || !vol->mounted)
    return;
  flush_metadata(vol);
  if(vol->groups) {
    kfree(vol->groups);
    vol->groups = NULL;
  }
  vol->mounted = false;
}
