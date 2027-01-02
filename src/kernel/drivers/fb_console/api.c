/**
 * @file src/kernel/drivers/fb_console/api.c
 * @brief Runtime framebuffer text console with UTF-8 and ANSI/CSI support.
 *
 * A write changes the cells (ansi.c, csi.c, grid.c), then they are drawn
 * (render.c, cell.c) with the built-in Latin-1 font or the atlas that the shell
 * gives.
 * Takes over the framebuffer from the early boot logger once kmalloc is up.
 */

#include <alcor2/arch/pit.h>
#include <alcor2/drivers/fb_console.h>
#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

fb_console_ctx_t fb_ctx;

/** @brief Shortest time between two renders. What changes in between is drawn
 * by the timer, so a program that prints a lot does not wait for the screen. */
#define RENDER_PERIOD_NS 16000000ull

#define BLINK_PERIOD_NS  500000000ull

static void render_now(u64 now)
{
  render();
  fb_ctx.render_pending = false;
  fb_ctx.next_render    = now + RENDER_PERIOD_NS;
}

bool fb_console_init(void *fb, u64 width, u64 height, u64 pitch, u16 bpp)
{
  fb_ctx.base           = fb;
  fb_ctx.width          = width;
  fb_ctx.height         = height;
  fb_ctx.pitch          = pitch;
  fb_ctx.bytes_pp       = bytes_pp_from_bpp(bpp);
  fb_ctx.cell_w         = FONT_W;
  fb_ctx.cell_h         = FONT_H;
  fb_ctx.default_fg     = CATPPUCCIN_MOCHA_TEXT;
  fb_ctx.default_bg     = CATPPUCCIN_MOCHA_BASE;
  fb_ctx.cur_fg         = fb_ctx.default_fg;
  fb_ctx.cur_bg         = fb_ctx.default_bg;
  fb_ctx.blink_on       = true;
  fb_ctx.cursor_visible = true;
  return grid_resize((int)(width / FONT_W), (int)(height / FONT_H));
}

void fb_console_write(const void *buf, size_t len)
{
  if(fb_ctx.yielded || !fb_ctx.cells)
    return;
  fb_ctx.writing = true;
  if(!fb_ctx.started) /* the boot messages are still on the screen */
    forget_screen();
  fb_ctx.started = true;

  const u8 *bytes = buf;
  for(size_t i = 0; i < len; i++)
    feed_byte(bytes[i]);

  u64 now               = pit_get_ns();
  fb_ctx.view           = 0;
  fb_ctx.blink_on       = true;
  fb_ctx.next_blink     = now + BLINK_PERIOD_NS;
  fb_ctx.render_pending = true;
  if(now >= fb_ctx.next_render)
    render_now(now);
  fb_ctx.writing = false;
}

void fb_console_tick(void)
{
  if(fb_ctx.yielded || fb_ctx.writing || !fb_ctx.started)
    return;
  u64 now = pit_get_ns();
  if(now >= fb_ctx.next_blink) {
    fb_ctx.blink_on       = !fb_ctx.blink_on;
    fb_ctx.next_blink     = now + BLINK_PERIOD_NS;
    fb_ctx.render_pending = true;
  }
  if(apply_scroll_request() || arrow_moved())
    fb_ctx.render_pending = true;
  if(fb_ctx.render_pending && now >= fb_ctx.next_render)
    render_now(now);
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
}

/* Fills the margins too: the program may have painted over them. */
void fb_console_reclaim(void)
{
  if(fb_ctx.cells) {
    fb_ctx.started = true;
    forget_screen();
    render_now(pit_get_ns());
  }
  fb_ctx.yielded = false;
}
