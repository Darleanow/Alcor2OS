/**
 * @file src/kernel/drivers/fb_console/cell.c
 * @brief Cell-to-pixel rendering for the framebuffer console.
 *
 * Turns one @ref fb_cell_t into a rectangle of framebuffer pixels via the
 * userspace atlas (32-bpp fast path or per-pixel for other depths) or the
 * compiled-in Latin-1 bitmap fallback.
 */

#include <alcor2/types.h>
#include <drivers/console/font.h>
#include <kernel/drivers/fb_console/internal.h>

/**
 * @brief Framebuffer address of pixel (@p px_x, @p y), 32 bpp only.
 *
 * @param px_x  Pixel column.
 * @param y     Pixel row.
 * @return Address of the pixel, 4-byte aligned.
 */
static inline volatile u32 *fb_row_at(u32 px_x, u32 y)
{
  return (volatile u32 *)(fb_ctx.base + (u64)y * fb_ctx.pitch + (u64)px_x * 4u);
}

/**
 * @brief Bytes per atlas pixel, rounded up from @c atlas_bpp.
 *
 * @return Bytes per atlas pixel (1..4).
 */
static inline u32 atlas_pixel_stride(void)
{
  return (fb_ctx.atlas_bpp + 7u) / 8u;
}

/**
 * @brief Atlas cell width clamped to the live cell width.
 *
 * @return Effective glyph width in pixels.
 */
static inline u32 atlas_blit_width(void)
{
  return (fb_ctx.atlas_cell_w < (u32)fb_ctx.cell_w) ? fb_ctx.atlas_cell_w
                                                    : (u32)fb_ctx.cell_w;
}

/**
 * @brief Companion of @ref atlas_blit_width for the height axis.
 *
 * @return Effective glyph height in pixels.
 */
static inline u32 atlas_blit_height(void)
{
  return (fb_ctx.atlas_cell_h < (u32)fb_ctx.cell_h) ? fb_ctx.atlas_cell_h
                                                    : (u32)fb_ctx.cell_h;
}

/**
 * @brief Bg-fill every framebuffer row inside the cell at (@p px_x, @p px_y).
 *
 * Shared by the space fast path and the smaller-than-cell atlas pre-pass.
 * Without the pre-pass, the uncovered margin would keep stale pixels.
 *
 * @param px_x   Cell left-edge in framebuffer pixels.
 * @param px_y   Cell top-edge in framebuffer pixels.
 * @param bg_pk  0xFF000000 | bg, pre-packed for @ref fill32.
 */
static void fill_cell_bg_32bpp(u32 px_x, u32 px_y, u32 bg_pk)
{
  for(u32 gy = 0; gy < (u32)fb_ctx.cell_h; gy++)
    fill32(fb_row_at(px_x, px_y + gy), bg_pk, (u32)fb_ctx.cell_w);
}

/**
 * @brief Resolve @p cp / @p attr to an atlas glyph base pointer, or NULL when
 * no glyph is registered.
 *
 * @param cp    Cell codepoint.
 * @param attr  SGR attribute bits.
 * @return First byte of the glyph's pixel data, or NULL.
 */
static const u8 *atlas_glyph_base(u32 cp, u16 attr)
{
  u32 idx = atlas_lookup_attr(cp, attr);
  if(idx == ATLAS_NO_GLYPH || idx >= fb_ctx.atlas_n_glyphs)
    return NULL;
  return fb_ctx.atlas_pixels + (size_t)idx * (size_t)fb_ctx.atlas_cell_h *
                                   (size_t)fb_ctx.atlas_stride;
}

/**
 * @brief 32-bpp atlas blit - row-by-row alpha-blend with at most one bg fill.
 *
 * Pre-fills the cell with bg when the atlas glyph is smaller than the cell so
 * the uncovered margin doesn't keep stale pixels.
 *
 * @param c      Cell content.
 * @param px_x   Cell left-edge in framebuffer pixels.
 * @param px_y   Cell top-edge in framebuffer pixels.
 * @param eff_fg Effective foreground (post-reverse).
 * @param eff_bg Effective background (post-reverse).
 * @return @c true when the glyph was drawn; @c false on atlas miss.
 */
static bool blit_atlas_32bpp(
    const fb_cell_t *c, u32 px_x, u32 px_y, u32 eff_fg, u32 eff_bg
)
{
  u32 bg_pk = BGRA_OPAQUE_ALPHA | eff_bg;

  if(c->cp == ' ') {
    fill_cell_bg_32bpp(px_x, px_y, bg_pk);
    return true;
  }

  const u8 *glyph = atlas_glyph_base(c->cp, c->attr);
  if(!glyph)
    return false;

  u32 bypp   = atlas_pixel_stride();
  u32 cell_w = atlas_blit_width();
  u32 cell_h = atlas_blit_height();

  if(cell_w < (u32)fb_ctx.cell_w || cell_h < (u32)fb_ctx.cell_h)
    fill_cell_bg_32bpp(px_x, px_y, bg_pk);

  for(u32 gy = 0; gy < cell_h; gy++) {
    const u8 *src = glyph + (size_t)gy * (size_t)fb_ctx.atlas_stride;
    blend_glyph_row(
        fb_row_at(px_x, px_y + gy), src, cell_w, bypp, eff_fg, eff_bg
    );
  }
  return true;
}

/**
 * @brief Atlas blit for non-32-bpp framebuffers - per-pixel marshalling via
 * @ref fb_put_pixel.
 *
 * @return @c true when the glyph was drawn; @c false on atlas miss.
 */
static bool blit_atlas_slow(
    const fb_cell_t *c, u32 px_x, u32 px_y, u32 eff_fg, u32 eff_bg
)
{
  const u8 *glyph = atlas_glyph_base(c->cp, c->attr);
  if(!glyph)
    return false;

  u32 bypp   = atlas_pixel_stride();
  u32 cell_w = atlas_blit_width();
  u32 cell_h = atlas_blit_height();

  for(u32 gy = 0; gy < cell_h; gy++) {
    const u8 *src = glyph + (size_t)gy * (size_t)fb_ctx.atlas_stride;
    for(u32 gx = 0; gx < cell_w; gx++)
      fb_put_pixel(
          px_x + gx, px_y + gy,
          blend_rgb(eff_fg, eff_bg, src[gx * bypp + (bypp == 4u ? 3u : 0u)])
      );
  }
  return true;
}

/**
 * @brief Latin-1 bitmap fallback - bg-fill the cell, then plot the set bits of
 * the 8x16 font glyph centred inside the cell.
 *
 * Used when no atlas is registered or the codepoint has no atlas glyph.
 * Codepoints past 0xff are drawn as @c '?'.
 *
 * @param cp      Codepoint to render.
 * @param px_x    Cell left-edge in framebuffer pixels.
 * @param px_y    Cell top-edge in framebuffer pixels.
 * @param eff_fg  Effective foreground.
 * @param eff_bg  Effective background.
 */
static void
    blit_bitmap_glyph(u32 cp, u32 px_x, u32 px_y, u32 eff_fg, u32 eff_bg)
{
  for(int gy = 0; gy < fb_ctx.cell_h; gy++)
    for(int gx = 0; gx < fb_ctx.cell_w; gx++)
      fb_put_pixel(px_x + (u32)gx, px_y + (u32)gy, eff_bg);

  int gx_off      = (fb_ctx.cell_w > FONT_W) ? (fb_ctx.cell_w - FONT_W) / 2 : 0;
  int gy_off      = (fb_ctx.cell_h > FONT_H) ? (fb_ctx.cell_h - FONT_H) / 2 : 0;
  const u8 *glyph = font_latin1[cp <= 0xFFu ? cp : '?'];
  for(int gy = 0; gy < FONT_H && gy < fb_ctx.cell_h; gy++) {
    u8 bits = glyph[gy];
    for(int gx = 0; gx < FONT_W && gx < fb_ctx.cell_w; gx++)
      if((bits & (0x80u >> gx)) != 0)
        fb_put_pixel(
            px_x + (u32)(gx_off + gx), px_y + (u32)(gy_off + gy), eff_fg
        );
  }
}

/**
 * @brief Paint the SGR underline bar at the bottom of the cell - 32-bpp only.
 *
 * @ref blit_atlas_slow does not draw underlines.
 *
 * @param px_x    Cell left-edge.
 * @param px_y    Cell top-edge.
 * @param eff_fg  Effective foreground.
 */
static void blit_underline_32bpp(u32 px_x, u32 px_y, u32 eff_fg)
{
  u32 uline_color = BGRA_OPAQUE_ALPHA | eff_fg;
  u32 uline_y     = px_y + (u32)fb_ctx.cell_h - UNDERLINE_THICKNESS_PX;
  for(u32 uy = uline_y; uy < px_y + (u32)fb_ctx.cell_h; uy++)
    fill32(fb_row_at(px_x, uy), uline_color, (u32)fb_ctx.cell_w);
}

void blit_cell_data(const fb_cell_t *c, int col, int row)
{
  fb_cell_t hidden;
  if((c->attr & FB_ATTR_BLINK) && !fb_ctx.cell_blink_on) {
    hidden    = *c;
    hidden.cp = ' ';
    c         = &hidden;
  }
  u32  eff_fg = (c->attr & FB_ATTR_REVERSE) ? c->bg : c->fg;
  u32  eff_bg = (c->attr & FB_ATTR_REVERSE) ? c->fg : c->bg;
  u32  px_x   = (u32)fb_ctx.margin_x + (u32)col * (u32)fb_ctx.cell_w;
  u32  px_y   = (u32)fb_ctx.margin_y + (u32)row * (u32)fb_ctx.cell_h;

  bool drawn = false;
  if(fb_ctx.atlas_active) {
    if(fb_ctx.bytes_pp == 4u)
      drawn = blit_atlas_32bpp(c, px_x, px_y, eff_fg, eff_bg);
    else
      drawn = blit_atlas_slow(c, px_x, px_y, eff_fg, eff_bg);
  }
  if(!drawn)
    blit_bitmap_glyph(c->cp, px_x, px_y, eff_fg, eff_bg);

  if((c->attr & FB_ATTR_UNDERLINE) && fb_ctx.base && fb_ctx.bytes_pp == 4u)
    blit_underline_32bpp(px_x, px_y, eff_fg);
}

void blit_cell(int col, int row)
{
  blit_cell_data(cell_at(col, row), col, row);
}
