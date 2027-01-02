/**
 * @file src/kernel/drivers/fb_console/api.c
 * @brief Runtime framebuffer text console with UTF-8 and ANSI/CSI support.
 *
 * Maintains an in-RAM cell grid, blits glyphs via the compiled-in Latin-1
 * bitmap or a userspace-supplied Fira atlas, and renders scrollback history.
 * Takes over the framebuffer from the early boot logger once kmalloc is up.
 */

#include <alcor2/drivers/fb_console.h>
#include <alcor2/drivers/mouse.h>
#include <alcor2/kstdlib.h>
#include <alcor2/mm/heap.h>
#include <alcor2/types.h>
#include <drivers/console/font.h>
#include <kernel/drivers/fb_console/internal.h>

fb_console_ctx_t fb_ctx;

/**
 * @brief Populate @c fb_ctx with the geometry from Limine + the boot-time
 * defaults (Latin-1 cell size, zero margin, Catppuccin palette).
 *
 * @param fb      MMIO base of the framebuffer.
 * @param width   Framebuffer width in pixels.
 * @param height  Framebuffer height in pixels.
 * @param pitch   Bytes per scanline.
 * @param bpp     Bits per pixel.
 */
static void
    fb_console_init_ctx(void *fb, u64 width, u64 height, u64 pitch, u16 bpp)
{
  fb_ctx.base       = fb;
  fb_ctx.width      = width;
  fb_ctx.height     = height;
  fb_ctx.pitch      = pitch;
  fb_ctx.bytes_pp   = bytes_pp_from_bpp(bpp);
  fb_ctx.cell_w     = FONT_W;
  fb_ctx.cell_h     = FONT_H;
  fb_ctx.margin_x   = 0;
  fb_ctx.margin_y   = 0;
  fb_ctx.cols       = (int)(width / (u64)fb_ctx.cell_w);
  fb_ctx.rows       = (int)(height / (u64)fb_ctx.cell_h);
  fb_ctx.default_fg = CATPPUCCIN_MOCHA_TEXT;
  fb_ctx.default_bg = CATPPUCCIN_MOCHA_BASE;
  fb_ctx.cur_fg     = fb_ctx.default_fg;
  fb_ctx.cur_bg     = fb_ctx.default_bg;
  fb_ctx.cx = fb_ctx.cy = 0;
  fb_ctx.scroll_top     = 0;
  fb_ctx.scroll_bot     = fb_ctx.rows - 1;
  fb_ctx.utf8_rem       = 0;
  fb_ctx.blink_ticks    = FB_BLINK_PERIOD_TICKS;
  fb_ctx.blink_on       = 1;
  fb_ctx.cell_blink_on  = 1;
  fb_ctx.cur_attr       = 0;
  fb_ctx.cursor_visible = 1;
  fb_ctx.yielded        = false;
}

/**
 * @brief Allocate the cell grid and prime every cell with the default empty
 * state.
 *
 * @return @c true on success, @c false on kmalloc failure.
 */
static bool fb_console_alloc_grid(void)
{
  size_t total = (size_t)fb_ctx.rows * (size_t)fb_ctx.cols;
  fb_ctx.cells = kmalloc(total * sizeof(fb_cell_t));
  if(!fb_ctx.cells)
    return false;
  for(size_t i = 0; i < total; i++) {
    fb_ctx.cells[i].cp    = ' ';
    fb_ctx.cells[i].fg    = fb_ctx.default_fg;
    fb_ctx.cells[i].bg    = fb_ctx.default_bg;
    fb_ctx.cells[i].attr  = 0;
    fb_ctx.cells[i].dirty = 0;
  }
  return true;
}

bool fb_console_init(void *fb, u64 width, u64 height, u64 pitch, u16 bpp)
{
  fb_console_init_ctx(fb, width, height, pitch, bpp);
  if(!fb_console_alloc_grid())
    return false;
  scrollback_alloc_for(fb_ctx.cols);
  flush_ci_ensure(fb_ctx.cols);
  return true;
}

void fb_console_write_begin(void)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  scrollback_exit();
  fb_ctx.batch_r0 = fb_ctx.rows;
  fb_ctx.batch_r1 = -1;
  caret_invalidate_in_batch();
  fb_ctx.in_batch = true;
}

void fb_console_write_raw(const void *buf, size_t len)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  const u8 *p = buf;
  for(size_t i = 0; i < len; i++)
    feed_byte(p[i]);
}

void fb_console_write_end(void)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  fb_ctx.in_batch = false;
  flush_pending_scroll();
  flush_batch();
  fb_ctx.blink_ticks = FB_BLINK_PERIOD_TICKS;
  fb_ctx.blink_on    = 1;
  caret_paint();
}

void fb_console_write(const void *buf, size_t len)
{
  fb_console_write_begin();
  fb_console_write_raw(buf, len);
  fb_console_write_end();
}

/**
 * @brief Mark every blinking cell dirty and update the dirty-row range.
 *
 * Called once per blink half-period so SGR-blink cells get repainted with the
 * new phase.
 */
static void mark_blink_cells_dirty(void)
{
  fb_ctx.batch_r0 = fb_ctx.rows;
  fb_ctx.batch_r1 = -1;
  for(int r = 0; r < fb_ctx.rows; r++)
    for(int c = 0; c < fb_ctx.cols; c++) {
      fb_cell_t *cell = cell_at(c, r);
      if(!(cell->attr & FB_ATTR_BLINK))
        continue;
      cell->dirty = 1;
      batch_add_rows(r, r);
    }
}

/**
 * @brief Flip the blink phase and repaint every cell that depends on it.
 *
 * Repaint is batched (one VRAM pass for every blinking cell) and the mouse
 * cursor is dropped beforehand because the same scanlines are about to be
 * overwritten - the next @ref mouse_cursor_render redraws cleanly.
 */
static void blink_tick(void)
{
  fb_ctx.blink_on      = !fb_ctx.blink_on;
  fb_ctx.cell_blink_on = fb_ctx.blink_on;
  fb_ctx.blink_ticks   = FB_BLINK_PERIOD_TICKS;
  mark_blink_cells_dirty();
  if(fb_ctx.batch_r0 <= fb_ctx.batch_r1) {
    flush_batch();
    mouse_cursor_drop();
  }
  caret_refresh();
}

void fb_console_tick(void)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  if(fb_ctx.blink_ticks == 0)
    blink_tick();
  else
    fb_ctx.blink_ticks--;
  mouse_cursor_render();
}

void fb_console_get_size(int *cols, int *rows)
{
  if(cols)
    *cols = fb_ctx.cols;
  if(rows)
    *rows = fb_ctx.rows;
}

void fb_console_fill_winsize(k_winsize_t *out)
{
  int cols = KTERM_WINSIZE_FALLBACK_COLS;
  int rows = KTERM_WINSIZE_FALLBACK_ROWS;
  fb_console_get_size(&cols, &rows);
  if(cols <= 0)
    cols = KTERM_WINSIZE_FALLBACK_COLS;
  if(rows <= 0)
    rows = KTERM_WINSIZE_FALLBACK_ROWS;
  out->row    = rows;
  out->col    = cols;
  out->xpixel = 0;
  out->ypixel = 0;
}

bool fb_console_app_cursor_keys(void)
{
  return fb_ctx.app_cursor_keys;
}

void fb_console_yield(void)
{
  fb_ctx.yielded = true;
  mouse_cursor_drop();
}

/* Fills the margins too: the program may have painted over them. */
void fb_console_reclaim(void)
{
  fb_ctx.yielded = false;
  mouse_cursor_drop();
  if(!fb_ctx.cells)
    return;
  if(fb_ctx.base && fb_ctx.bytes_pp == 4u)
    for(u32 y = 0; y < fb_ctx.height; y++)
      fill32(
          (volatile u32 *)(fb_ctx.base + (u64)y * fb_ctx.pitch),
          BGRA_OPAQUE_ALPHA | fb_ctx.default_bg, fb_ctx.width
      );
  scrollback_drop_pending();
  for(int r = 0; r < fb_ctx.rows; r++)
    for(int c = 0; c < fb_ctx.cols; c++)
      blit_cell(c, r);
  caret_clear_drawn();
  caret_paint();
}
