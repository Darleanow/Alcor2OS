/**
 * @file src/kernel/drivers/fb_console/atlas_install.c
 * @brief Installs the glyph atlas that the shell gives.
 */

#include <alcor2/drivers/fb_console.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/mm/vmm.h>
#include <alcor2/proc/signal.h>
#include <alcor2/sys/user.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief Check the sizes and the addresses, before anything is allocated. */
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

/** @brief Copy the atlas: the program that gave it can end. */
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
