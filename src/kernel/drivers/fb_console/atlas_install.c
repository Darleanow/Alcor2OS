/**
 * @file src/kernel/drivers/fb_console/atlas_install.c
 * @brief Userspace atlas submission pipeline for the framebuffer console.
 *
 * Implements @ref fb_console_set_atlas and its phases: validate descriptor ->
 * mirror user buffers into kernel copies -> reflow the cell grid when cell
 * geometry changes -> repaint + broadcast @c SIGWINCH.
 */

#include <alcor2/drivers/fb_console.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/signal.h>
#include <alcor2/sys/user.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/**
 * @brief Validate @p meta and the user buffers it points at.
 *
 * Nothing is allocated before both the sizes and the user addresses are
 * checked.
 *
 * @param meta      Atlas descriptor copied from userspace.
 * @param cp_bytes  Out: size of the codepoint map in bytes, for the install
 *                  step to reuse.
 * @return @c true if the descriptor is safe to copy; @c false otherwise.
 */
static bool validate_atlas_meta(const fb_console_atlas_t *meta, u64 *cp_bytes)
{
  if(!meta || !atlas_meta_is_sane(meta))
    return false;
  if(!user_range_ok(meta->pixels_user, meta->pixels_size))
    return false;
  *cp_bytes = (u64)meta->n_cp * sizeof(u32);
  if(!user_range_ok(meta->cp_map_user, *cp_bytes))
    return false;
  return true;
}

/**
 * @brief Mirror the user-side atlas into kernel-owned buffers and publish
 *        every field of @p meta into @c fb_ctx.atlas_*.
 *
 * The copy is what lets the kernel keep rendering after the submitting process
 * @c munmap's its source. The previous atlas is freed.
 *
 * @param meta      Validated descriptor.
 * @param cp_bytes  Size of the codepoint map (from @ref validate_atlas_meta).
 * @return 0 on success, -1 if either copy buffer kmalloc failed (state
 *         unchanged in that case).
 */
static int install_atlas_payload(const fb_console_atlas_t *meta, u64 cp_bytes)
{
  u8  *new_pixels = kmalloc(meta->pixels_size);
  u32 *new_cp_map = kmalloc(cp_bytes);
  if(!new_pixels || !new_cp_map) {
    if(new_pixels)
      kfree(new_pixels);
    if(new_cp_map)
      kfree(new_cp_map);
    return -1;
  }
  /* Current proc's CR3 is active during the syscall: user VAs are mapped. */
  kmemcpy(new_pixels, (const void *)(u64)meta->pixels_user, meta->pixels_size);
  kmemcpy(new_cp_map, (const void *)(u64)meta->cp_map_user, cp_bytes);

  if(fb_ctx.atlas_pixels)
    kfree(fb_ctx.atlas_pixels);
  if(fb_ctx.atlas_cp_map)
    kfree(fb_ctx.atlas_cp_map);

  fb_ctx.atlas_pixels      = new_pixels;
  fb_ctx.atlas_cp_map      = new_cp_map;
  fb_ctx.atlas_cell_w      = meta->cell_w;
  fb_ctx.atlas_cell_h      = meta->cell_h;
  fb_ctx.atlas_stride      = meta->stride_bytes;
  fb_ctx.atlas_bpp         = meta->bpp;
  fb_ctx.atlas_n_glyphs    = meta->n_glyphs;
  fb_ctx.atlas_n_cp        = meta->n_cp;
  fb_ctx.atlas_fallback    = meta->fallback_idx;
  fb_ctx.atlas_bold_base   = meta->bold_offset;
  fb_ctx.atlas_italic_base = meta->italic_offset;
  fb_ctx.atlas_active      = true;
  return 0;
}

/**
 * @brief Compute the new column/row counts that fit @p new_cell_w/h pixels
 * inside the framebuffer with @ref FB_CONSOLE_MARGIN on each side.
 *
 * At least 1x1.
 *
 * @param new_cell_w  Cell width in pixels.
 * @param new_cell_h  Cell height in pixels.
 * @param new_cols    Out: column count.
 * @param new_rows    Out: row count.
 */
static void compute_grid_dims(
    int new_cell_w, int new_cell_h, int *new_cols, int *new_rows
)
{
  *new_cols = ((int)fb_ctx.width - 2 * FB_CONSOLE_MARGIN) / new_cell_w;
  *new_rows = ((int)fb_ctx.height - 2 * FB_CONSOLE_MARGIN) / new_cell_h;
  if(*new_cols < 1)
    *new_cols = 1;
  if(*new_rows < 1)
    *new_rows = 1;
}

/**
 * @brief Resize the grid when the cells of the new atlas have another size.
 *
 * The content is lost. Without memory the old grid stays, and the glyphs are
 * cut to its cells.
 */
static void reflow_grid_for_atlas(const fb_console_atlas_t *meta)
{
  int cell_w = (int)meta->cell_w;
  int cell_h = (int)meta->cell_h;
  if(cell_w == fb_ctx.cell_w && cell_h == fb_ctx.cell_h &&
     fb_ctx.margin == FB_CONSOLE_MARGIN)
    return;

  int cols, rows;
  compute_grid_dims(cell_w, cell_h, &cols, &rows);
  if(!grid_resize(cols, rows))
    return;
  fb_ctx.cell_w = cell_w;
  fb_ctx.cell_h = cell_h;
  fb_ctx.margin = FB_CONSOLE_MARGIN;
}

int fb_console_set_atlas(const fb_console_atlas_t *meta)
{
  u64 cp_bytes;
  if(!validate_atlas_meta(meta, &cp_bytes))
    return -1;

  int old_cols   = fb_ctx.cols;
  int old_rows   = fb_ctx.rows;
  fb_ctx.writing = true;
  int ret        = install_atlas_payload(meta, cp_bytes);
  if(ret == 0) {
    reflow_grid_for_atlas(meta);
    if(!fb_ctx.yielded)
      fb_console_reclaim();
  }
  fb_ctx.writing = false;

  if(fb_ctx.cols != old_cols || fb_ctx.rows != old_rows)
    proc_signal_broadcast(SIGWINCH);
  return ret;
}
