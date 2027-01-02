/**
 * @file platform/atlas.c
 * @brief Draws the characters of the font and gives them to the console.
 */

#include <alcor2/fb_console_ioctl.h>
#include <ft2build.h>
#include <shell/atlas.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H

/* In pixels. */
#define CELL_W     16
#define CELL_H     30
#define FONT_PX    26
#define BASELINE   24 /* the rest of the cell is for the descenders */
#define CENTER_X   (CELL_W / 2)
#define CENTER_Y   (CELL_H / 2)
#define ARC_RADIUS (CELL_W / 4)

#define CELL_BYTES ((size_t)CELL_W * CELL_H)

static const struct
{
  uint32_t first, last;
} ranges[] = {
    {0x0020, 0x007E}, /* ASCII */
    {0x00A0, 0x00FF}, /* Latin-1 */
    {0x2190, 0x21FF}, /* arrows */
    {0x2500, 0x257F}, /* box drawing */
    {0x2580, 0x259F}, /* blocks */
};

#define RANGE_COUNT (sizeof(ranges) / sizeof(ranges[0]))
#define MAP_SIZE    0x2600u     /* above the last character */
#define NO_GLYPH    0xFFFFFFFFu /* the console has its own font for these */

/* The atlas has all the glyphs in the first style, then in the second... */
typedef enum
{
  REGULAR,
  BOLD,
  ITALIC,
  STYLE_COUNT
} style_t;

enum
{
  NORTH = 1,
  SOUTH = 2,
  EAST  = 4,
  WEST  = 8
};

/* The lines of the font do not reach the sides of the cell, which would leave
 * gaps between two cells: these ones are drawn here. */
static const struct
{
  uint32_t codepoint;
  int      arms;
  bool     round;
} lines[] = {
    {0x2500, EAST | WEST,                 false}, /* ─ */
    {0x2502, NORTH | SOUTH,               false}, /* │ */
    {0x250C, EAST | SOUTH,                false}, /* ┌ */
    {0x2510, WEST | SOUTH,                false}, /* ┐ */
    {0x2514, EAST | NORTH,                false}, /* └ */
    {0x2518, WEST | NORTH,                false}, /* ┘ */
    {0x251C, NORTH | SOUTH | EAST,        false}, /* ├ */
    {0x2524, NORTH | SOUTH | WEST,        false}, /* ┤ */
    {0x252C, EAST | WEST | SOUTH,         false}, /* ┬ */
    {0x2534, EAST | WEST | NORTH,         false}, /* ┴ */
    {0x253C, NORTH | SOUTH | EAST | WEST, false}, /* ┼ */
    {0x256D, EAST | SOUTH,                true }, /* ╭ */
    {0x256E, WEST | SOUTH,                true }, /* ╮ */
    {0x256F, WEST | NORTH,                true }, /* ╯ */
    {0x2570, EAST | NORTH,                true }, /* ╰ */
};

#define LINE_COUNT (sizeof(lines) / sizeof(lines[0]))

/* Lines are two pixels wide: a dot is the pixel and those above and before. */
static void draw_dot(uint8_t *cell, int x, int y)
{
  for(int dy = -1; dy <= 0; dy++)
    for(int dx = -1; dx <= 0; dx++)
      if(x + dx >= 0 && x + dx < CELL_W && y + dy >= 0 && y + dy < CELL_H)
        cell[(y + dy) * CELL_W + x + dx] = 0xff;
}

/* From the sides of the cell to @p gap pixels from its center. */
static void draw_arms(uint8_t *cell, int arms, int gap)
{
  for(int x = 0; x <= CELL_W; x++)
    if((arms & WEST && x <= CENTER_X - gap) ||
       (arms & EAST && x >= CENTER_X + gap))
      draw_dot(cell, x, CENTER_Y);
  for(int y = 0; y <= CELL_H; y++)
    if((arms & NORTH && y <= CENTER_Y - gap) ||
       (arms & SOUTH && y >= CENTER_Y + gap))
      draw_dot(cell, CENTER_X, y);
}

/* Quarter of a circle between the two arms (Bresenham). */
static void draw_arc(uint8_t *cell, int arms)
{
  int toward_x = arms & EAST ? 1 : -1;
  int toward_y = arms & SOUTH ? 1 : -1;
  int circle_x = CENTER_X + toward_x * ARC_RADIUS;
  int circle_y = CENTER_Y + toward_y * ARC_RADIUS;
  int a        = ARC_RADIUS;
  int b        = 0;
  int error    = 1 - ARC_RADIUS;
  while(a >= b) {
    draw_dot(cell, circle_x - toward_x * a, circle_y - toward_y * b);
    draw_dot(cell, circle_x - toward_x * b, circle_y - toward_y * a);
    b++;
    if(error >= 0)
      a--;
    error += error < 0 ? 2 * b + 1 : 2 * (b - a) + 1;
  }
}

static bool draw_line(uint8_t *cell, uint32_t codepoint)
{
  for(size_t i = 0; i < LINE_COUNT; i++) {
    if(lines[i].codepoint != codepoint)
      continue;
    draw_arms(cell, lines[i].arms, lines[i].round ? ARC_RADIUS : 0);
    if(lines[i].round)
      draw_arc(cell, lines[i].arms);
    return true;
  }
  return false;
}

static bool
    draw_glyph(uint8_t *cell, FT_Face face, uint32_t codepoint, style_t style)
{
  if(draw_line(cell, codepoint))
    return true;
  if(FT_Load_Char(face, codepoint, FT_LOAD_RENDER) != 0)
    return false;
  FT_GlyphSlot slot = face->glyph;
  if(style == BOLD)
    FT_GlyphSlot_Embolden(slot);
  else if(style == ITALIC)
    FT_GlyphSlot_Oblique(slot);

  int left = slot->bitmap_left > 0 ? slot->bitmap_left : 0;
  int top  = BASELINE - slot->bitmap_top;
  for(int row = 0; row < (int)slot->bitmap.rows; row++) {
    const uint8_t *source =
        slot->bitmap.buffer + (ptrdiff_t)row * slot->bitmap.pitch;
    int y = top + row;
    for(int col = 0; col < (int)slot->bitmap.width; col++)
      if(y >= 0 && y < CELL_H && left + col < CELL_W)
        cell[y * CELL_W + left + col] = source[col];
  }
  return true;
}

/* Glyph 0 is for the characters that are not in the map. */
static void draw_atlas(
    uint8_t *pixels, uint32_t *map, FT_Face face, uint32_t glyphs_per_style
)
{
  for(uint32_t i = 0; i < MAP_SIZE; i++)
    map[i] = NO_GLYPH;
  for(int style = REGULAR; style < STYLE_COUNT; style++) {
    uint8_t *cell = pixels + (size_t)style * glyphs_per_style * CELL_BYTES;
    (void)draw_glyph(cell, face, '?', (style_t)style);
    uint32_t glyph = 1;
    for(size_t r = 0; r < RANGE_COUNT; r++)
      for(uint32_t c = ranges[r].first; c <= ranges[r].last; c++, glyph++)
        if(draw_glyph(cell + glyph * CELL_BYTES, face, c, (style_t)style))
          map[c] = glyph;
  }
}

static int submit(FT_Face face)
{
  uint32_t glyphs_per_style = 1;
  for(size_t r = 0; r < RANGE_COUNT; r++)
    glyphs_per_style += ranges[r].last - ranges[r].first + 1;
  uint32_t  glyphs = glyphs_per_style * STYLE_COUNT;
  uint8_t  *pixels = calloc(glyphs, CELL_BYTES);
  uint32_t *map    = malloc(MAP_SIZE * sizeof(*map));
  int       result = -1;
  if(pixels && map) {
    draw_atlas(pixels, map, face, glyphs_per_style);
    fb_console_atlas_t atlas = {
        .pixels_user   = (uintptr_t)pixels,
        .pixels_size   = (uint32_t)(glyphs * CELL_BYTES),
        .cell_w        = CELL_W,
        .cell_h        = CELL_H,
        .stride_bytes  = CELL_W,
        .bpp           = 8,
        .n_glyphs      = glyphs,
        .cp_map_user   = (uintptr_t)map,
        .n_cp          = MAP_SIZE,
        .fallback_idx  = 0,
        .bold_offset   = BOLD * glyphs_per_style,
        .italic_offset = ITALIC * glyphs_per_style,
    };
    result = ioctl(STDOUT_FILENO, FB_CONSOLE_SET_ATLAS, &atlas);
  }
  free(pixels);
  free(map);
  return result;
}

int atlas_submit(const char *font_path)
{
  FT_Library library;
  if(FT_Init_FreeType(&library) != 0)
    return -1;
  int     result = -1;
  FT_Face face;
  if(FT_New_Face(library, font_path, 0, &face) == 0) {
    if(FT_Set_Pixel_Sizes(face, 0, FONT_PX) == 0)
      result = submit(face);
    FT_Done_Face(face);
  }
  FT_Done_FreeType(library);
  return result;
}
