/**
 * @file src/fs/ext2/blockmap.c
 * @brief Direct + indirect block resolution and reservation for ext2.
 *
 * ext2 spreads a file's blocks across three regions: 12 direct entries in the
 * inode, then a single-indirect block, then a double-indirect block, then a
 * triple-indirect block. @ref get_block_num walks them read-only; @ref
 * alloc_file_block grows the indirect tree on demand; @ref free_inode_blocks
 * undoes both passes.
 */

#include <alcor2/errno.h>
#include <alcor2/fs/ext2.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <fs/ext2/internal.h>

/**
 * @brief Number of u32 block-pointer slots per indirect block.
 *
 * @param vol  Volume (block size is per-mount).
 * @return Fan-out of one indirect block.
 */
static inline u32 ptrs_per_block(const ext2_volume_t *vol)
{
  return vol->block_size / sizeof(u32);
}

/**
 * @brief Allocate a fresh block, zero it, and bill the inode for it.
 *
 * For data and indirect blocks alike.
 *
 * @param vol              Target volume.
 * @param preferred_group  Locality hint for @ref alloc_block.
 * @param inode            Inode whose @c i_blocks gets bumped on success.
 * @return Block number on success, 0 if @ref alloc_block returns 0.
 */
static u32 alloc_zeroed_block(
    ext2_volume_t *vol, u32 preferred_group, ext2_inode_t *inode
)
{
  u32 block = alloc_block(vol, preferred_group);
  if(block == 0)
    return 0;
  u8  *zero = kzalloc(vol->block_size);
  bool ok   = zero && vol_write_block(vol, block, zero) >= 0;
  if(zero)
    kfree(zero);
  if(!ok) {
    free_block(vol, block);
    return 0;
  }
  inode->i_blocks += vol->block_size / EXT2_SECTOR_SIZE;
  return block;
}

/**
 * @brief Read slot @p slot_idx out of indirect block @p indirect_block.
 *
 * @p indirect_block @c == @c 0 means "this branch of the tree was never
 * allocated". I/O errors read as holes too.
 *
 * @param vol             Volume.
 * @param indirect_block  Block number of the indirect block, or 0 for hole.
 * @param slot_idx        Index inside the indirect block.
 * @return Slot value, or 0 on hole / OOM / I/O failure.
 */
static u32 read_indirect_slot(
    const ext2_volume_t *vol, u32 indirect_block, u32 slot_idx
)
{
  if(indirect_block == 0)
    return 0;
  u32 *buf = kmalloc(vol->block_size);
  if(!buf)
    return 0;
  if(vol_read_block(vol, indirect_block, buf) < 0) {
    kfree(buf);
    return 0;
  }
  u32 result = buf[slot_idx];
  kfree(buf);
  return result;
}

/**
 * @brief Resolve slot @p slot_idx of @p indirect_block; allocate it if hole.
 *
 * Read-modify-write of one indirect-block slot. On hole, allocates a fresh
 * zeroed child block via @ref alloc_zeroed_block, plugs it into the slot, and
 * writes the parent indirect block back.
 *
 * @param vol              Volume.
 * @param inode            Inode being grown (forwarded to @ref
 * alloc_zeroed_block).
 * @param indirect_block   Parent indirect block (must already exist).
 * @param slot_idx         Slot inside the parent.
 * @param preferred_group  Locality hint.
 * @return Slot value (existing or freshly allocated), 0 on OOM / I/O fail.
 */
static u32 ensure_indirect_slot(
    ext2_volume_t *vol, ext2_inode_t *inode, u32 indirect_block, u32 slot_idx,
    u32 preferred_group
)
{
  u32 *buf = kmalloc(vol->block_size);
  if(!buf)
    return 0;
  if(vol_read_block(vol, indirect_block, buf) < 0) {
    kfree(buf);
    return 0;
  }
  u32 child = buf[slot_idx];
  if(child == 0) {
    child = alloc_zeroed_block(vol, preferred_group, inode);
    if(child == 0) {
      kfree(buf);
      return 0;
    }
    buf[slot_idx] = child;
    if(vol_write_block(vol, indirect_block, buf) < 0) {
      free_block(vol, child);
      inode->i_blocks -= vol->block_size / EXT2_SECTOR_SIZE;
      child = 0;
    }
  }
  kfree(buf);
  return child;
}

/**
 * @brief Resolve top-level inode slot @p slot_idx; allocate it if hole.
 *
 * Analogue of @ref ensure_indirect_slot for the @c i_block[] array, which
 * lives inside the inode itself rather than in a separately-stored
 * indirect block. No read-modify-write because the inode is the caller's
 * own in-memory copy.
 *
 * @param vol              Volume.
 * @param inode            Inode (mutated in place).
 * @param slot_idx         Index into @c inode->i_block[].
 * @param preferred_group  Locality hint.
 * @return Block number (existing or freshly allocated), 0 on alloc fail.
 */
static u32 ensure_inode_slot(
    ext2_volume_t *vol, ext2_inode_t *inode, u32 slot_idx, u32 preferred_group
)
{
  if(inode->i_block[slot_idx] == 0)
    inode->i_block[slot_idx] = alloc_zeroed_block(vol, preferred_group, inode);
  return inode->i_block[slot_idx];
}

u32 get_block_num(
    const ext2_volume_t *vol, const ext2_inode_t *inode, u32 file_block
)
{
  const u32 ppb = ptrs_per_block(vol);
  if(file_block < EXT2_NDIR_BLOCKS)
    return inode->i_block[file_block];
  file_block -= EXT2_NDIR_BLOCKS;
  if(file_block < ppb)
    return read_indirect_slot(vol, inode->i_block[EXT2_IND_BLOCK], file_block);
  file_block -= ppb;
  if(file_block < ppb * ppb) {
    u32 ind = read_indirect_slot(
        vol, inode->i_block[EXT2_DIND_BLOCK], file_block / ppb
    );
    return read_indirect_slot(vol, ind, file_block % ppb);
  }
  file_block -= ppb * ppb;
  u32 dind = read_indirect_slot(
      vol, inode->i_block[EXT2_TIND_BLOCK], file_block / (ppb * ppb)
  );
  u32 rem = file_block % (ppb * ppb);
  u32 ind = read_indirect_slot(vol, dind, rem / ppb);
  return read_indirect_slot(vol, ind, rem % ppb);
}

u32 alloc_file_block(
    ext2_volume_t *vol, ext2_inode_t *inode, u32 file_block, u32 preferred_group
)
{
  const u32 ppb = ptrs_per_block(vol);
  if(file_block < EXT2_NDIR_BLOCKS)
    return ensure_inode_slot(vol, inode, file_block, preferred_group);
  file_block -= EXT2_NDIR_BLOCKS;
  if(file_block < ppb) {
    u32 ind = ensure_inode_slot(vol, inode, EXT2_IND_BLOCK, preferred_group);
    return ind ? ensure_indirect_slot(
                     vol, inode, ind, file_block, preferred_group
                 )
               : 0;
  }
  file_block -= ppb;
  if(file_block < ppb * ppb) {
    u32 dind = ensure_inode_slot(vol, inode, EXT2_DIND_BLOCK, preferred_group);
    if(!dind)
      return 0;
    u32 ind = ensure_indirect_slot(
        vol, inode, dind, file_block / ppb, preferred_group
    );
    return ind ? ensure_indirect_slot(
                     vol, inode, ind, file_block % ppb, preferred_group
                 )
               : 0;
  }
  file_block -= ppb * ppb;
  u32 tind = ensure_inode_slot(vol, inode, EXT2_TIND_BLOCK, preferred_group);
  if(!tind)
    return 0;
  u32 dind = ensure_indirect_slot(
      vol, inode, tind, file_block / (ppb * ppb), preferred_group
  );
  if(!dind)
    return 0;
  u32 rem = file_block % (ppb * ppb);
  u32 ind = ensure_indirect_slot(vol, inode, dind, rem / ppb, preferred_group);
  return ind ? ensure_indirect_slot(vol, inode, ind, rem % ppb, preferred_group)
             : 0;
}

/**
 * @brief Free the blocks under @p *slot from number @p first onwards.
 *
 * @param slot   Block number, cleared when the whole subtree is freed.
 * @param depth  Levels of indirection: 0 for a data block.
 * @param first  First data block to free, counted inside the subtree.
 */
static void free_subtree(
    ext2_volume_t *vol, ext2_inode_t *inode, u32 *slot, u32 depth, u32 first
)
{
  if(*slot == 0)
    return;
  if(depth > 0) {
    u32  ppb  = ptrs_per_block(vol);
    u32  span = depth == 1 ? 1 : depth == 2 ? ppb : ppb * ppb;
    u32 *ptrs = kmalloc(vol->block_size);
    if(!ptrs)
      return;
    if(vol_read_block(vol, *slot, ptrs) >= 0) {
      for(u32 i = first / span; i < ppb; i++)
        free_subtree(
            vol, inode, &ptrs[i], depth - 1,
            i == first / span ? first % span : 0
        );
      if(first > 0)
        vol_write_block(vol, *slot, ptrs);
    }
    kfree(ptrs);
  }
  if(first == 0) {
    free_block(vol, *slot);
    inode->i_blocks -= vol->block_size / EXT2_SECTOR_SIZE;
    *slot = 0;
  }
}

void free_blocks_from(ext2_volume_t *vol, ext2_inode_t *inode, u32 first_block)
{
  for(u32 i = first_block; i < EXT2_NDIR_BLOCKS; i++)
    free_subtree(vol, inode, &inode->i_block[i], 0, 0);

  u32 ppb   = ptrs_per_block(vol);
  u32 start = EXT2_NDIR_BLOCKS;
  u32 count = ppb;
  for(u32 depth = 1; depth <= 3; depth++) {
    u32 first = first_block > start ? first_block - start : 0;
    if(first < count)
      free_subtree(
          vol, inode, &inode->i_block[EXT2_IND_BLOCK + depth - 1], depth, first
      );
    start += count;
    count *= ppb;
  }
}
