/**
 * @file src/kernel/drivers/fb_console/sgr.c
 * @brief CSI m: colours and attributes of the text.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief SGR codes, from ECMA-48 and xterm. */
enum
{
  SGR_RESET          = 0,
  SGR_BOLD           = 1,
  SGR_ITALIC         = 3,
  SGR_UNDERLINE      = 4,
  SGR_BLINK          = 5,
  SGR_REVERSE        = 7,
  SGR_NO_BOLD        = 22,
  SGR_NO_ITALIC      = 23,
  SGR_NO_UNDERLINE   = 24,
  SGR_NO_BLINK       = 25,
  SGR_NO_REVERSE     = 27,
  SGR_FG_BASE        = 30,
  SGR_FG_END         = 37,
  SGR_FG_EXTENDED    = 38,
  SGR_FG_DEFAULT     = 39,
  SGR_BG_BASE        = 40,
  SGR_BG_END         = 47,
  SGR_BG_EXTENDED    = 48,
  SGR_BG_DEFAULT     = 49,
  SGR_FG_BRIGHT_BASE = 90,
  SGR_FG_BRIGHT_END  = 97,
  SGR_BG_BRIGHT_BASE = 100,
  SGR_BG_BRIGHT_END  = 107,
  /* Second parameter of 38 and 48. */
  SGR_EXT_FORM_TRUECOLOR = 2,
  SGR_EXT_FORM_256       = 5
};

static void sgr_reset(void)
{
  fb_ctx.cur_fg   = fb_ctx.default_fg;
  fb_ctx.cur_bg   = fb_ctx.default_bg;
  fb_ctx.cur_attr = 0;
}

/** @return false if @p p is not an attribute. */
static bool sgr_apply_attr(int p)
{
  switch(p) {
  case SGR_BOLD:
    fb_ctx.cur_attr |= FB_ATTR_BOLD;
    return true;
  case SGR_ITALIC:
    fb_ctx.cur_attr |= FB_ATTR_ITALIC;
    return true;
  case SGR_UNDERLINE:
    fb_ctx.cur_attr |= FB_ATTR_UNDERLINE;
    return true;
  case SGR_BLINK:
    fb_ctx.cur_attr |= FB_ATTR_BLINK;
    return true;
  case SGR_REVERSE:
    fb_ctx.cur_attr |= FB_ATTR_REVERSE;
    return true;
  case SGR_NO_BOLD:
    fb_ctx.cur_attr &= ~FB_ATTR_BOLD;
    return true;
  case SGR_NO_ITALIC:
    fb_ctx.cur_attr &= ~FB_ATTR_ITALIC;
    return true;
  case SGR_NO_UNDERLINE:
    fb_ctx.cur_attr &= ~FB_ATTR_UNDERLINE;
    return true;
  case SGR_NO_BLINK:
    fb_ctx.cur_attr &= ~FB_ATTR_BLINK;
    return true;
  case SGR_NO_REVERSE:
    fb_ctx.cur_attr &= ~FB_ATTR_REVERSE;
    return true;
  default:
    return false;
  }
}

/** @return false if @p p is not one of the 16 colours or a default. */
static bool sgr_apply_basic_color(int p)
{
  if(p == SGR_FG_DEFAULT) {
    fb_ctx.cur_fg = fb_ctx.default_fg;
    return true;
  }
  if(p == SGR_BG_DEFAULT) {
    fb_ctx.cur_bg = fb_ctx.default_bg;
    return true;
  }
  if(p >= SGR_FG_BASE && p <= SGR_FG_END) {
    fb_ctx.cur_fg = ansi16_fg[p - SGR_FG_BASE];
    return true;
  }
  if(p >= SGR_FG_BRIGHT_BASE && p <= SGR_FG_BRIGHT_END) {
    fb_ctx.cur_fg = ansi16_fg_bright[p - SGR_FG_BRIGHT_BASE];
    return true;
  }
  if(p >= SGR_BG_BASE && p <= SGR_BG_END) {
    fb_ctx.cur_bg = ansi16_fg[p - SGR_BG_BASE];
    return true;
  }
  if(p >= SGR_BG_BRIGHT_BASE && p <= SGR_BG_BRIGHT_END) {
    fb_ctx.cur_bg = ansi16_fg[p - SGR_BG_BRIGHT_BASE];
    return true;
  }
  return false;
}

/**
 * @brief 38;5;N and 38;2;R;G;B, or 48 for the background.
 *
 * @param pi  Index of the 38 or 48, moved to the last parameter of the colour.
 */
static bool sgr_apply_extended_color(const int *pv, int np, int *pi)
{
  int p = pv[*pi];
  if(p != SGR_FG_EXTENDED && p != SGR_BG_EXTENDED)
    return false;
  if(*pi + 2 >= np)
    return false;
  int form = pv[*pi + 1];
  u32 colour;
  if(form == SGR_EXT_FORM_256) {
    colour = ansi256_to_rgb((unsigned)pv[*pi + 2]);
    *pi += 2;
  } else if(form == SGR_EXT_FORM_TRUECOLOR && *pi + 4 < np) {
    colour = ((u32)pv[*pi + 2] & 0xFFu) << 16 |
             ((u32)pv[*pi + 3] & 0xFFu) << 8 | ((u32)pv[*pi + 4] & 0xFFu);
    *pi += 4;
  } else {
    return false;
  }
  if(p == SGR_FG_EXTENDED)
    fb_ctx.cur_fg = colour;
  else
    fb_ctx.cur_bg = colour;
  return true;
}

#define SGR_MAX_PARAMS 32

void csi_sgr(void)
{
  int pv[SGR_MAX_PARAMS];
  int np = csi_params(pv, SGR_MAX_PARAMS);
  if(np == 0) {
    sgr_reset();
    return;
  }
  for(int pi = 0; pi < np; pi++) {
    int p = pv[pi];
    if(p == SGR_RESET) {
      sgr_reset();
      continue;
    }
    if(sgr_apply_attr(p))
      continue;
    if(sgr_apply_basic_color(p))
      continue;
    (void)sgr_apply_extended_color(pv, np, &pi);
  }
}
