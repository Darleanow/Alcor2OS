/**
 * @file src/kernel/drivers/fb_console/cell.c
 * @brief Draws a cell, with the atlas of the shell or the built-in font.
 */

#include <alcor2/types.h>
#include <drivers/console/font.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief Address of a pixel, 32 bpp only. */
static inline volatile u32 *fb_row_at(u32 px_x, u32 y)
{
  return (volatile u32 *)(fb_ctx.base + (u64)y * fb_ctx.pitch + (u64)px_x * 4u);
}

static inline u32 atlas_pixel_stride(void)
{
  return (fb_ctx.atlas_bpp + 7u) / 8u;
}

static inline u32 atlas_blit_width(void)
{
  return (fb_ctx.atlas_cell_w < (u32)fb_ctx.cell_w) ? fb_ctx.atlas_cell_w
                                                    : (u32)fb_ctx.cell_w;
}

static inline u32 atlas_blit_height(void)
{
  return (fb_ctx.atlas_cell_h < (u32)fb_ctx.cell_h) ? fb_ctx.atlas_cell_h
                                                    : (u32)fb_ctx.cell_h;
}

static void fill_cell_bg_32bpp(u32 px_x, u32 px_y, u32 bg_pk)
{
  for(u32 gy = 0; gy < (u32)fb_ctx.cell_h; gy++)
    fill32(fb_row_at(px_x, px_y + gy), bg_pk, (u32)fb_ctx.cell_w);
}

/** @return NULL if the atlas does not have this character. */
static const u8 *atlas_glyph_base(u32 cp, u32 attr)
{
  u32 idx = atlas_lookup_attr(cp, attr);
  if(idx == ATLAS_NO_GLYPH || idx >= fb_ctx.atlas_n_glyphs)
    return NULL;
  return fb_ctx.atlas_pixels + (size_t)idx * (size_t)fb_ctx.atlas_cell_h *
                                   (size_t)fb_ctx.atlas_stride;
}

/** @return false if the atlas does not have this character. */
static bool blit_atlas_32bpp(const fb_cell_t *c, u32 px_x, u32 px_y)
{
  u32 bg_pk = BGRA_OPAQUE_ALPHA | c->bg;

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

  /* The glyph does not cover the cell. */
  if(cell_w < (u32)fb_ctx.cell_w || cell_h < (u32)fb_ctx.cell_h)
    fill_cell_bg_32bpp(px_x, px_y, bg_pk);

  for(u32 gy = 0; gy < cell_h; gy++) {
    const u8 *src = glyph + (size_t)gy * (size_t)fb_ctx.atlas_stride;
    blend_glyph_row(
        fb_row_at(px_x, px_y + gy), src, cell_w, bypp, c->fg, c->bg
    );
  }
  return true;
}

/** @brief Same for the other depths, pixel by pixel. */
static bool blit_atlas_slow(const fb_cell_t *c, u32 px_x, u32 px_y)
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
          blend_rgb(c->fg, c->bg, src[gx * bypp + (bypp == 4u ? 3u : 0u)])
      );
  }
  return true;
}

/** @brief Built-in Latin-1 font, centred in the cell. */
static void blit_bitmap_glyph(const fb_cell_t *c, u32 px_x, u32 px_y)
{
  for(int gy = 0; gy < fb_ctx.cell_h; gy++)
    for(int gx = 0; gx < fb_ctx.cell_w; gx++)
      fb_put_pixel(px_x + (u32)gx, px_y + (u32)gy, c->bg);

  int gx_off      = (fb_ctx.cell_w > FONT_W) ? (fb_ctx.cell_w - FONT_W) / 2 : 0;
  int gy_off      = (fb_ctx.cell_h > FONT_H) ? (fb_ctx.cell_h - FONT_H) / 2 : 0;
  const u8 *glyph = font_latin1[c->cp <= 0xFFu ? c->cp : '?'];
  for(int gy = 0; gy < FONT_H && gy < fb_ctx.cell_h; gy++) {
    u8 bits = glyph[gy];
    for(int gx = 0; gx < FONT_W && gx < fb_ctx.cell_w; gx++)
      if((bits & (0x80u >> gx)) != 0)
        fb_put_pixel(
            px_x + (u32)(gx_off + gx), px_y + (u32)(gy_off + gy), c->fg
        );
  }
}

static void blit_underline_32bpp(u32 px_x, u32 px_y, u32 fg)
{
  u32 uline_color = BGRA_OPAQUE_ALPHA | fg;
  u32 uline_y     = px_y + (u32)fb_ctx.cell_h - UNDERLINE_THICKNESS_PX;
  for(u32 uy = uline_y; uy < px_y + (u32)fb_ctx.cell_h; uy++)
    fill32(fb_row_at(px_x, uy), uline_color, (u32)fb_ctx.cell_w);
}

void draw_cell(const fb_cell_t *c, int col, int row)
{
  u32  px_x = (u32)(fb_ctx.margin + col * fb_ctx.cell_w);
  u32  px_y = (u32)(fb_ctx.margin + row * fb_ctx.cell_h);

  bool drawn = false;
  if(fb_ctx.atlas_active) {
    if(fb_ctx.bytes_pp == 4u)
      drawn = blit_atlas_32bpp(c, px_x, px_y);
    else
      drawn = blit_atlas_slow(c, px_x, px_y);
  }
  if(!drawn)
    blit_bitmap_glyph(c, px_x, px_y);

  if((c->attr & FB_ATTR_UNDERLINE) && fb_ctx.base && fb_ctx.bytes_pp == 4u)
    blit_underline_32bpp(px_x, px_y, c->fg);
}
