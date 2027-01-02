/**
 * @file src/kernel/drivers/fb_console/internal.h
 * @brief Shared state, types, and hot-path primitives for the fb_console
 * module split.
 *
 * Private to the fb_console sources, everyone else includes @c
 * <alcor2/drivers/fb_console.h>.
 */

#ifndef ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H
#define ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H

#include <alcor2/arch/pit.h>
#include <alcor2/fb_console_ioctl.h>
#include <alcor2/types.h>
#include <stdbool.h>
#include <stddef.h>

/** @brief PIT ticks between two blink phases: 0.5 s. */
#define FB_BLINK_PERIOD_TICKS (PIT_TICK_HZ / 2u)

/** @brief Built-in Latin-1 glyph width in pixels. Used for the bitmap-font
 * fallback path when no userspace atlas has been registered. */
#define FONT_W 8

/** @brief Built-in Latin-1 glyph height in pixels (see @ref FONT_W). */
#define FONT_H 16

/** @brief Pixel padding around the cell grid once an atlas takes over.
 * Zero at boot so the bitmap path fills the screen edge to edge; bumped to
 * this once a higher-res atlas is loaded, giving glyphs breathing room. */
#define FB_CONSOLE_MARGIN 20

/** @brief Lines of history retained in the scrollback ring. */
#define SCROLLBACK_ROWS 500

/** @brief Sentinel returned by @ref atlas_lookup when no glyph maps the
 * codepoint. Sized to never collide with a real atlas index (max 16384). */
#define ATLAS_NO_GLYPH 0xFFFFFFFFu

/* The ATLAS_*_MAX caps below bound damage from a buggy or malicious userspace
 * atlas. Before raising one, check that the products in fb_console_set_atlas
 * still fit in size_t. */

/** @brief Max cell side in pixels. */
#define ATLAS_CELL_DIM_MAX 64u

/** @brief Max distinct glyph slots in the atlas. */
#define ATLAS_N_GLYPHS_MAX 16384u

/** @brief Max codepoints in the @c cp_map lookup table. Caps the kmalloc the
 * kernel makes to mirror @c cp_map_user. */
#define ATLAS_N_CP_MAX 0x4000u

/** @brief Max byte size of the atlas pixel buffer (16 MiB). */
#define ATLAS_PIXELS_BYTES_MAX (16u * 1024u * 1024u)

/** @brief Max bytes-per-pixel per atlas pixel: 4 for RGBA, 1 for FreeType
 * grayscale. */
#define ATLAS_MAX_BYTES_PER_PIXEL 4u

/** @brief SGR 5: blinking text - gated by the global blink phase in tick. */
#define FB_ATTR_BLINK (1u << 0)

/** @brief SGR 1: bold - picks the bold sub-atlas when one is registered. */
#define FB_ATTR_BOLD (1u << 1)

/** @brief SGR 3: italic - picks the italic sub-atlas when one is registered. */
#define FB_ATTR_ITALIC (1u << 2)

/** @brief SGR 4: underline - drawn as a 2 px bar under the glyph row. */
#define FB_ATTR_UNDERLINE (1u << 3)

/** @brief SGR 7: reverse video - swaps fg/bg at blit time, not in the cell. */
#define FB_ATTR_REVERSE (1u << 4)

/** @brief DEC private mode 1 (DECCKM) - when set, cursor keys send SS3
 * sequences (@c \\EOA) instead of CSI (@c \\E[A). ncurses' keypad() toggles
 * this via the terminfo smkx string. */
#define DEC_PM_APP_CURSOR_KEYS 1

/** @brief DEC private mode 25 - cursor visibility. */
#define DEC_PM_CURSOR_VISIBLE 25

/** @brief Alpha byte set to opaque in a 0xAARRGGBB packed pixel. */
#define BGRA_OPAQUE_ALPHA 0xFF000000u

/** @brief Tab stops every 8 cells. ANSI/xterm default. */
#define TAB_WIDTH 8

/** @brief Pixel thickness of the SGR underline bar drawn below the glyph row.
 */
#define UNDERLINE_THICKNESS_PX 2u

/* The default fg/bg the console boots into. They match the userspace theme. */

/** @brief Catppuccin Mocha "Text" - default foreground colour. */
#define CATPPUCCIN_MOCHA_TEXT 0xcdd6f4u

/** @brief Catppuccin Mocha "Base" - default background colour. */
#define CATPPUCCIN_MOCHA_BASE 0x1e1e2eu

/** @brief Where the parser is inside an escape sequence. */
typedef enum
{
  ESC_NONE,   /**< Plain text. */
  ESC_SEEN,   /**< After @c ESC. */
  ESC_CSI,    /**< Inside @c ESC@c [, filling @c esc_buf. */
  ESC_CHARSET /**< After @c ESC@c ( or @c ESC@c ). */
} esc_state_t;

/**
 * @brief One cell of the text grid.
 *
 * Kept compact so the kmalloc'd grid stays small at high rows*cols.
 */
typedef struct
{
  u32 cp;    /**< Unicode codepoint at this cell. */
  u32 fg;    /**< RGB foreground. */
  u32 bg;    /**< RGB background. */
  u16 attr;  /**< SGR attribute bits (FB_ATTR_*). */
  u16 dirty; /**< Batch-blit dirty flag: 1 = needs blit at @ref flush_batch. */
} fb_cell_t;

/**
 * @brief Per-driver runtime state for the framebuffer console.
 */
typedef struct
{
  /* Framebuffer */
  volatile u8 *base;
  u64          width, height, pitch;
  u8           bytes_pp;

  /* Cell grid (kmalloc'd at init). */
  fb_cell_t *cells;
  int        rows, cols; /* in cells */
  int        cx, cy;     /* cursor in cell coords */

  /* Cell pixel dimensions. Defaults to the compiled-in Latin-1 bitmap size;
   * an atlas submission can replace them with its own cell_w / cell_h. */
  int cell_w, cell_h;

  /* Grid offset in pixels from the framebuffer origin (top-left padding).
   * Zero at boot so the bitmap path fills the screen; bumped to
   * FB_CONSOLE_MARGIN once an atlas takes over. */
  int margin_x, margin_y;

  /* Default colors (used for SGR resets). */
  u32 default_fg, default_bg;
  u32 cur_fg, cur_bg;
  u8  cur_attr;      /* current SGR attribute bits (FB_ATTR_*) */
  u8  cell_blink_on; /* cell blink display phase: 1=visible, 0=hidden */

  /* UTF-8 decoder state. */
  u32 utf8_partial;
  u8  utf8_rem;

  /* Escape-sequence parser. */
  esc_state_t esc_state;
  u8          esc_len;
  char        esc_buf[64];
  u8          g0_acs;  /* 1 once `ESC ( 0` has selected DEC Special Graphics. */
  u32         last_cp; /* last emitted codepoint, replayed by CSI REP (`b`). */

  /* Saved cursor for ESC 7/8 + CSI s/u. */
  int saved_cx, saved_cy;

  /* DECSTBM scrolling region (inclusive, 0-based). Initialised to the full
   * grid by the init path; ESC [ Pt ; Pb r (DECSTBM) reprograms it. ESC M
   * (RI) honours these bounds when scrolling so that line
   * editors using the "set region + reverse-index" trick to insert a line
   * work as expected. */
  int scroll_top, scroll_bot;

  /* Cursor blink: counts down one PIT tick at a time; reloaded with
   * FB_BLINK_PERIOD_TICKS. */
  u16 blink_ticks;
  u8  blink_on;
  u8  cursor_visible;

  /* DECCKM: when set, cursor keys send SS3 (\EOA) instead of CSI (\E[A).
   * ncurses' keypad(TRUE) toggles this via the terminfo smkx string. */
  bool app_cursor_keys;

  /* fb yielded to a userspace mmap-er (e.g. doom). */
  bool yielded;

  /* Batch-blit mode: when true, put_cp_at_cursor/erase_rect mark cell
   * dirty rather than blitting immediately. flush_batch() drains them.
   * batch_r0..batch_r1 track the inclusive dirty row range so flush_batch
   * can skip the full 80x25 scan when only a few rows changed. */
  bool in_batch;
  int  batch_r0, batch_r1;

  /* Userspace-submitted glyph atlas; bitmap font is the fallback. */
  bool atlas_active;
  u8  *atlas_pixels; /* kernel buffer copy. */
  u32 *atlas_cp_map; /* kernel buffer copy: u32[atlas_n_cp]. */
  u32  atlas_cell_w, atlas_cell_h;
  u32  atlas_stride;
  u32  atlas_bpp;
  u32  atlas_n_glyphs;
  u32  atlas_n_cp;
  u32  atlas_fallback;
  u32  atlas_bold_base;   /* first bold glyph slot; 0 = no bold atlas   */
  u32  atlas_italic_base; /* first italic glyph slot; 0 = no italic atlas */
} fb_console_ctx_t;

/** @brief The framebuffer console singleton. Defined in @c api.c. */
extern fb_console_ctx_t fb_ctx;

/** @brief Cell at (@p col, @p row) of the live grid. */
static inline fb_cell_t *cell_at(int col, int row)
{
  return &fb_ctx.cells[(size_t)row * (size_t)fb_ctx.cols + (size_t)col];
}

/** @brief Add rows @p r0 to @p r1 to the rows that @ref flush_batch visits. */
static inline void batch_add_rows(int r0, int r1)
{
  if(r0 < fb_ctx.batch_r0)
    fb_ctx.batch_r0 = r0;
  if(r1 > fb_ctx.batch_r1)
    fb_ctx.batch_r1 = r1;
}

/**
 * @brief 32-bit splat using @c rep @c stosl.
 *
 * @param dst  Destination start; must be 4-byte aligned and writable.
 * @param val  32-bit pattern to splat.
 * @param n    Count of 32-bit words.
 */
static inline void fill32(volatile u32 *dst, u32 val, u32 n)
{
  __asm__ volatile("rep stosl" : "+D"(dst), "+c"(n) : "a"(val) : "memory");
}

/** @brief Mix two packed colours, @p a of 255 being all @p fg. */
static inline u32 blend_rgb(u32 fg, u32 bg, u32 a)
{
  if(a == 0)
    return bg;
  if(a == 255u)
    return fg;
  u32 inv = 255u - a;
  /* Red and blue are 16 bits apart, one multiplication does both. 0x80 rounds
   * to the nearest. */
  u32 rb = (fg & 0xFF00FFu) * a + (bg & 0xFF00FFu) * inv + 0x800080u;
  u32 g  = ((fg >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * inv + 0x80u;
  return ((rb >> 8) & 0xFF00FFu) | (g & 0xFF00u);
}

/**
 * @brief Draw one row of an atlas glyph.
 *
 * @param dst   Destination pixels.
 * @param src   Glyph row in the atlas.
 * @param n     Pixels to draw.
 * @param bypp  Bytes per atlas pixel: 1 is the coverage, 4 is RGBA.
 * @param fg    0xRRGGBB text colour.
 * @param bg    0xRRGGBB background colour.
 */
static inline void blend_glyph_row(
    volatile u32 *dst, const u8 *src, u32 n, u32 bypp, u32 fg, u32 bg
)
{
  src += (bypp == 4u) ? 3 : 0;
  for(u32 i = 0; i < n; i++, src += bypp)
    dst[i] = BGRA_OPAQUE_ALPHA | blend_rgb(fg, bg, *src);
}

/**
 * @brief Map a hardware @c bpp value (32/24/16) to bytes-per-pixel.
 *
 * Unknown depths count as 32 bpp.
 *
 * @param bpp  Bits per pixel reported by the bootloader/framebuffer request.
 * @return Bytes per pixel (1..4).
 */
u8 bytes_pp_from_bpp(u16 bpp);

/**
 * @brief Write one pixel of @p color at (@p x, @p y) honouring the
 * framebuffer's current @c bytes_pp.
 *
 * Writes outside of the framebuffer are dropped.
 *
 * @param x      Pixel column, in framebuffer coordinates.
 * @param y      Pixel row, in framebuffer coordinates.
 * @param color  0xRRGGBB; alpha is forced to 0xFF for 32 bpp.
 */
void fb_put_pixel(u32 x, u32 y, u32 color);

/**
 * @brief Resolve @p cp to an atlas glyph slot.
 *
 * @param cp  Unicode codepoint to look up.
 * @return The glyph index, or @ref ATLAS_NO_GLYPH if no atlas is registered
 *         and the codepoint is not covered (caller falls back to bitmap).
 */
u32 atlas_lookup(u32 cp);

/**
 * @brief Like @ref atlas_lookup, but follow the bold/italic sub-atlas offset
 * when the requested attribute is set.
 *
 * @param cp    Unicode codepoint.
 * @param attr  Cell SGR bits; only @ref FB_ATTR_BOLD / @ref FB_ATTR_ITALIC
 *              are consulted here.
 * @return Glyph slot for the styled variant, or the plain slot if the variant
 *         is unavailable, or @ref ATLAS_NO_GLYPH.
 */
u32 atlas_lookup_attr(u32 cp, u16 attr);

/**
 * @brief Reject a userspace atlas descriptor whose sizes/bounds would
 * misbehave inside the renderer.
 *
 * The kernel allocates and walks buffers based on these numbers.
 *
 * @param meta  Descriptor copied from userspace.
 * @return @c true if all fields fit the @c ATLAS_*_MAX caps.
 */
bool atlas_meta_is_sane(const fb_console_atlas_t *meta);

/**
 * @brief Render an arbitrary cell value at grid position (col, row).
 *
 * The cell may come from the scrollback ring.
 *
 * @param c    Cell content to render.
 * @param col  Grid column.
 * @param row  Grid row.
 */
void blit_cell_data(const fb_cell_t *c, int col, int row);

/**
 * @brief Render @c fb_ctx.cells[row * cols + col].
 *
 * @param col  Grid column.
 * @param row  Grid row.
 */
void blit_cell(int col, int row);

/**
 * @brief Re-blit the cell currently showing the inverted caret block,
 * restoring the glyph beneath it. Idempotent: no-op when nothing is painted.
 */
void caret_erase(void);

/**
 * @brief Paint the caret at the current @c fb_ctx.cx/cy by drawing the cell
 * with fg/bg swapped. Records the position so a later @ref caret_erase can
 * undo the inversion.
 */
void caret_paint(void);

/**
 * @brief @ref caret_erase then @ref caret_paint.
 */
void caret_refresh(void);

/**
 * @brief Drop the @c last-drawn tracker without repainting.
 *
 * Used by paths that overwrite the cell themselves (full repaint, scroll,
 * fb yield/reclaim) - they need the caret machinery to forget the previous
 * position so the next @ref caret_paint records a fresh one.
 */
void caret_clear_drawn(void);

/**
 * @brief Mark the cell currently under the caret dirty for the next
 * @ref flush_batch and forget the tracker.
 */
void caret_invalidate_in_batch(void);

/**
 * @brief Move the top row off the grid into the scrollback ring and shift
 * every remaining row up. Increments the pending-scroll counter so the next
 * flush copies pixels in a single move.
 */
void scroll_one(void);

/**
 * @brief Scroll the current DECSTBM region down by one row (reverse-index
 * semantics): rows @c [scroll_top, scroll_bot-1] move to @c [scroll_top+1,
 * scroll_bot], and the top row of the region is blanked with the current
 * SGR background. Cells outside the region are untouched. Used by the
 * @c ESC@c M (RI) handler.
 */
void scroll_region_down(void);

/**
 * @brief Repaint the visible grid from the scrollback ring blended with the
 * live cells, based on the current scroll-up offset. Called when entering
 * scrollback mode or scrolling within it.
 */
void scrollback_repaint(void);

/**
 * @brief Drop back to the live view (scroll offset = 0) and mark every cell
 * dirty so the next @ref flush_batch repaints what the scrollback overlay
 * had been hiding.
 */
void scrollback_exit(void);

/**
 * @brief Drain the pending-scroll counter: copies pixels up in one MMIO blit
 * and marks the freshly exposed rows dirty for the next @ref flush_batch.
 * No-op when no scrolls are pending.
 */
void flush_pending_scroll(void);

/**
 * @brief (Re)allocate the scrollback ring for @p cols columns; existing
 * contents are dropped (cell coordinates do not survive a column reflow).
 *
 * @param cols  New column count.
 */
void scrollback_alloc_for(int cols);

/**
 * @brief Forget pending scrolls without flushing them. Used by paths that
 * are about to repaint the entire grid anyway (fb_console_reclaim,
 * fb_console_set_atlas) - flushing first would just waste a VRAM copy.
 */
void scrollback_drop_pending(void);

/**
 * @brief Erase the software mouse cursor if it is painted, so the scrollback
 * pixel-move does not drag a stale copy along. Called by
 * @ref flush_pending_scroll just before the kmemcpy.
 */
void mouse_cursor_invalidate_for_scroll(void);

/**
 * @brief Paint or move the software mouse cursor. Early-outs when the pointer
 * has not moved since the last call, so this is free at rest and as smooth as
 * the tick rate in motion. Called from the PIT tick path.
 */
void mouse_cursor_render(void);

/**
 * @brief Forget the painted-at position without erasing pixels. Used by paths
 * that are about to repaint the whole framebuffer themselves (yield, reclaim,
 * blink-driven re-blit) - the cursor's pixels will be overwritten anyway, so
 * the next @ref mouse_cursor_render must redraw rather than skip-as-unchanged.
 */
void mouse_cursor_drop(void);

/**
 * @brief Grow the per-row scratch used by @ref flush_batch to at least
 * @p cols entries. Called on grid init and whenever a SET_ATLAS reflow
 * widens the grid.
 *
 * @param cols  Minimum capacity in cells.
 */
void flush_ci_ensure(int cols);

/**
 * @brief Repaint every dirty cell in the [@c batch_r0, @c batch_r1] row range
 * in one VRAM pass, then clear their @c dirty bits.
 *
 * The fast 32-bpp path resolves atlas glyphs once per cell into the scratch,
 * then walks scanline-by-scanline; the slow path falls back to @ref blit_cell.
 */
void flush_batch(void);

/**
 * @brief Write one Unicode codepoint at the cell cursor and advance.
 *
 * Wraps at the right margin (scrolls if needed) and either marks the cell
 * dirty (batch mode) or blits it immediately. Skips identical-content writes
 * because editors often repaint unchanged lines.
 *
 * @param cp  Unicode codepoint to write.
 */
void put_cp_at_cursor(u32 cp);

/**
 * @brief Catppuccin Mocha colours of @c SGR @c 30..37, also used as
 * backgrounds (@c SGR @c 40..47).
 */
extern const u32 ansi16_fg[8];

/** @brief Bright foreground palette (@c SGR @c 90..97). See @ref ansi16_fg. */
extern const u32 ansi16_fg_bright[8];

/**
 * @brief Resolve an xterm 256-colour palette index to a 0xRRGGBB triplet.
 *
 * @param idx  Palette index 0..255.
 * @return Packed RGB.
 */
u32 ansi256_to_rgb(unsigned idx);

/**
 * @brief Parse up to @p maxn decimal parameters from @c esc_buf into @p pv.
 *
 * Empty parameters are 0, as in xterm.
 *
 * @param pv    Destination buffer.
 * @param maxn  Capacity of @p pv.
 * @return Number of params parsed.
 */
int csi_params(int *pv, int maxn);

/**
 * @brief @c CSI @c m - Select Graphic Rendition: colours and attributes.
 */
void csi_sgr(void);

/**
 * @brief Run the @c CSI sequence held in @c esc_buf.
 */
void handle_csi(void);

/**
 * @brief Push one byte through the ANSI/CSI/charset state machine.
 *
 * Recognised sequences mutate @c fb_ctx.cur_* / @c fb_ctx.cx / cy directly;
 * bytes that survive the parser fall through to UTF-8 decoding and
 * @ref put_cp_at_cursor.
 *
 * @param b  Input byte.
 */
void feed_byte(u8 b);

#endif /* ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H */
