/**
 * @file src/kernel/drivers/fb_console/internal.h
 * @brief State and functions shared by the files of the console.
 */

#ifndef ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H
#define ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H

#include <alcor2/fb_console_ioctl.h>
#include <alcor2/types.h>
#include <stdbool.h>
#include <stddef.h>

/** @brief Size of the built-in font, used until the shell gives an atlas. */
#define FONT_W 8
#define FONT_H 16

/** @brief Pixels around the grid once there is an atlas. */
#define FB_CONSOLE_MARGIN 20

/** @brief Rows kept above the screen. */
#define HISTORY_ROWS 500

/** @brief Returned by @ref atlas_lookup for a character that is not there. */
#define ATLAS_NO_GLYPH 0xFFFFFFFFu

/* Limits of an atlas, which comes from user space. Before raising one, check
 * that the products in fb_console_set_atlas still fit in size_t. */
#define ATLAS_CELL_DIM_MAX        64u
#define ATLAS_N_GLYPHS_MAX        16384u
#define ATLAS_N_CP_MAX            0x4000u
#define ATLAS_PIXELS_BYTES_MAX    (16u * 1024u * 1024u)
#define ATLAS_MAX_BYTES_PER_PIXEL 4u

/* Attributes of a cell. */
#define FB_ATTR_BLINK     (1u << 0)
#define FB_ATTR_BOLD      (1u << 1)
#define FB_ATTR_ITALIC    (1u << 2)
#define FB_ATTR_UNDERLINE (1u << 3)
#define FB_ATTR_REVERSE   (1u << 4)

/** @brief DECCKM: the arrow keys send ESC O A instead of ESC [ A. ncurses asks
 * for it. */
#define DEC_PM_APP_CURSOR_KEYS 1

#define DEC_PM_CURSOR_VISIBLE  25

#define BGRA_OPAQUE_ALPHA      0xFF000000u

#define TAB_WIDTH              8

#define UNDERLINE_THICKNESS_PX 2u

/* Default colours, those of the theme of the shell. */
#define CATPPUCCIN_MOCHA_TEXT 0xcdd6f4u
#define CATPPUCCIN_MOCHA_BASE 0x1e1e2eu

/** @brief Where the parser is inside an escape sequence. */
typedef enum
{
  ESC_NONE,   /**< Plain text. */
  ESC_SEEN,   /**< After @c ESC. */
  ESC_CSI,    /**< Inside @c ESC@c [, filling @c esc_buf. */
  ESC_CHARSET /**< After @c ESC@c ( or @c ESC@c ). */
} esc_state_t;

/** @brief One cell of the text grid. */
typedef struct
{
  u32 cp;   /**< Unicode codepoint. */
  u32 fg;   /**< 0xRRGGBB. */
  u32 bg;   /**< 0xRRGGBB. */
  u32 attr; /**< FB_ATTR_*. */
} fb_cell_t;

/** @brief Codepoint of a cell of the screen with any pixels in it. */
#define CP_UNKNOWN 0xFFFFFFFFu

typedef struct
{
  /* Framebuffer */
  volatile u8 *base;
  u64          width, height, pitch;
  u8           bytes_pp;

  /* Ring of HISTORY_ROWS + rows rows. The screen starts at row top, with up to
   * history rows before it. */
  fb_cell_t *cells;
  int        rows, cols; /* in cells */
  int        top;
  int        history;
  int        view;   /* rows of the history that are in view */
  int        cx, cy; /* cursor in cell coords */

  /* What the screen shows, rows * cols. */
  fb_cell_t *shown;

  /* Size of a cell in pixels. */
  int cell_w, cell_h;

  /* Pixels around the grid: 0 with the built-in font. */
  int margin;

  /* Default colors (used for SGR resets). */
  u32 default_fg, default_bg;
  u32 cur_fg, cur_bg;
  u32 cur_attr; /* current SGR attribute bits (FB_ATTR_*) */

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

  /* Scrolling region (DECSTBM), both rows included. */
  int  scroll_top, scroll_bot;

  bool blink_on; /* phase of the caret and of the blinking cells */
  bool cursor_visible;

  /* Dates in ns since boot. */
  u64  next_blink;
  u64  first_write; /* since the last render */
  u64  last_write;
  bool render_pending;

  /* See DEC_PM_APP_CURSOR_KEYS. */
  bool app_cursor_keys;

  /* False while the boot messages are on the screen. */
  bool started;

  /* fb yielded to a userspace mmap-er (e.g. doom). */
  bool yielded;

  /* A write is in progress: the timer must leave the screen alone. */
  volatile bool writing;

  /* Atlas of the shell, copied in the kernel. */
  bool atlas_active;
  u8  *atlas_pixels;
  u32 *atlas_cp_map; /* atlas_n_cp entries */
  u32  atlas_cell_w, atlas_cell_h;
  u32  atlas_stride;
  u32  atlas_bpp;
  u32  atlas_n_glyphs;
  u32  atlas_n_cp;
  u32  atlas_fallback;
  u32  atlas_bold_base;   /* first bold glyph, 0 if there is none */
  u32  atlas_italic_base; /* same for italic */
} fb_console_ctx_t;

extern fb_console_ctx_t fb_ctx;

/** @brief Cell of the screen. Negative rows are in the history. The cells of a
 * row follow each other. */
static inline fb_cell_t *cell_at(int col, int row)
{
  int ring = HISTORY_ROWS + fb_ctx.rows;
  int slot = (fb_ctx.top + row + ring) % ring;
  return &fb_ctx.cells[(size_t)slot * (size_t)fb_ctx.cols + (size_t)col];
}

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
 * @brief Draw one row of a glyph.
 *
 * @param bypp  Bytes per atlas pixel: 1 is the coverage, 4 is RGBA.
 */
static inline void blend_glyph_row(
    volatile u32 *dst, const u8 *src, u32 n, u32 bypp, u32 fg, u32 bg
)
{
  src += (bypp == 4u) ? 3 : 0;
  for(u32 i = 0; i < n; i++, src += bypp)
    dst[i] = BGRA_OPAQUE_ALPHA | blend_rgb(fg, bg, *src);
}

/** @brief Unknown depths count as 32 bpp. */
u8 bytes_pp_from_bpp(u16 bpp);

/** @brief Write a pixel. Nothing happens outside of the screen. */
void fb_put_pixel(u32 x, u32 y, u32 color);

/** @brief Fill the screen, margins included, with the default background. */
void clear_framebuffer(void);

/** @brief Glyph of a character, or ATLAS_NO_GLYPH. */
u32 atlas_lookup(u32 cp);

/** @brief Same in bold or italic, if the atlas has them. */
u32 atlas_lookup_attr(u32 cp, u32 attr);

/** @brief Whether the sizes given by user space are within the limits. */
bool atlas_meta_is_sane(const fb_console_atlas_t *meta);

/** @name grid.c
 * @{ */

/** @brief Replace the grid by an empty one, without history.
 * @return false without memory: the old one stays. */
bool grid_resize(int cols, int rows);

/** @brief Blank the cells from (@p x0, @p y0) to (@p x1, @p y1), both included,
 * with the current background. What is outside of the screen is ignored. */
void erase_rect(int y0, int x0, int y1, int x1);

/**
 * @brief Move rows @p top to @p bot by @p n, down when positive, and blank the
 * ones it uncovers. The rows that leave the range are lost.
 */
void move_rows(int top, int bot, int n);

/** @brief Move the cursor down, or scroll its region when it is at the end. */
void line_feed(void);

/** @brief Write a character at the cursor and advance, with wrapping. */
void put_cp_at_cursor(u32 cp);

/** @brief Scroll as the keyboard asked since the last call.
 * @return Whether the view changed. */
bool apply_scroll_request(void);

/** @} */

/** @name render.c, cell.c
 * @{ */

/** @brief Draw what changed since the last call. */
void render(void);

/** @brief Draw cells again at the next render: their pixels were overwritten.
 * The limits are included and can be outside of the screen. */
void forget_cells(int x0, int y0, int x1, int y1);

/** @brief Clear the pixels, and draw everything at the next render. */
void forget_screen(void);

/** @brief Draw a cell. Blink and reverse are for the caller. */
void draw_cell(const fb_cell_t *c, int col, int row);

/** @} */

/** @name mouse.c
 * @{ */

/** @brief Whether the arrow is not where the mouse is. */
bool arrow_moved(void);

/** @brief Before the cells are drawn: erase the arrow if the mouse moved.
 * @return Whether to call arrow_draw() after them. */
bool arrow_begin(void);

/** @brief Whether the arrow is over a part of a cell. */
bool arrow_covers(int col, int row);
void arrow_draw(void);

/** @brief The pixels of the arrow were overwritten. */
void arrow_forget(void);

/** @} */

/** @brief Colours 30 to 37, and 90 to 97. */
extern const u32 ansi16_fg[8];
extern const u32 ansi16_fg_bright[8];

/** @brief Colour of the xterm palette, 0 to 255. */
u32 ansi256_to_rgb(unsigned idx);

/** @brief Read the numbers of esc_buf. An empty one is 0, as in xterm.
 * @return How many there are. */
int  csi_params(int *pv, int maxn);

void csi_sgr(void);

/** @brief Run the sequence that is in esc_buf. */
void handle_csi(void);

/** @brief Entry of the parser. */
void feed_byte(u8 b);

#endif /* ALCOR2_KERNEL_DRIVERS_FB_CONSOLE_INTERNAL_H */
