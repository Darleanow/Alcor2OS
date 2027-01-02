/**
 * @file src/kernel/drivers/fb_console/ansi.c
 * @brief Escape sequences and UTF-8: turns the bytes into characters.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/** @brief DEC Special Graphics: the line drawing letters of ncurses. */
static u32 acs_to_unicode(u8 b)
{
  switch(b) {
  case '`':
    return 0x25C6u; /* ◆ */
  case 'a':
    return 0x2592u; /* ▒ */
  case 'f':
    return 0x00B0u; /* ° */
  case 'g':
    return 0x00B1u; /* ± */
  case 'j':
    return 0x2518u; /* ┘ */
  case 'k':
    return 0x2510u; /* ┐ */
  case 'l':
    return 0x250Cu; /* ┌ */
  case 'm':
    return 0x2514u; /* └ */
  case 'n':
    return 0x253Cu; /* ┼ */
  case 'q':
    return 0x2500u; /* ─ */
  case 't':
    return 0x251Cu; /* ├ */
  case 'u':
    return 0x2524u; /* ┤ */
  case 'v':
    return 0x2534u; /* ┴ */
  case 'w':
    return 0x252Cu; /* ┬ */
  case 'x':
    return 0x2502u; /* │ */
  case 'y':
    return 0x2264u; /* ≤ */
  case 'z':
    return 0x2265u; /* ≥ */
  case '|':
    return 0x2260u; /* ≠ */
  case '~':
    return 0x00B7u; /* · */
  default:
    return (u32)b;
  }
}

static void handle_control(u8 b)
{
  switch(b) {
  case '\n':
    fb_ctx.cx = 0;
    line_feed();
    return;
  case '\r':
    fb_ctx.cx = 0;
    return;
  case '\b':
    if(fb_ctx.cx > 0)
      fb_ctx.cx--;
    return;
  case '\t':
    fb_ctx.cx = (fb_ctx.cx + TAB_WIDTH) & ~(TAB_WIDTH - 1);
    if(fb_ctx.cx >= fb_ctx.cols)
      fb_ctx.cx = fb_ctx.cols - 1;
    return;
  default:
    return;
  }
}

/** @brief First letter that DEC Special Graphics replaces. */
#define ACS_FIRST 0x60u

static void emit_ascii(u8 b)
{
  if(fb_ctx.g0_acs && b >= ACS_FIRST) {
    put_cp_at_cursor(acs_to_unicode(b));
    return;
  }
  put_cp_at_cursor((u32)b);
}

/** @return false if @p b cannot start a sequence. */
static bool utf8_try_start(u8 b)
{
  if((b & 0xE0u) == 0xC0u) { /* 110xxxxx */
    fb_ctx.utf8_partial = b & 0x1Fu;
    fb_ctx.utf8_rem     = 1;
  } else if((b & 0xF0u) == 0xE0u) { /* 1110xxxx */
    fb_ctx.utf8_partial = b & 0x0Fu;
    fb_ctx.utf8_rem     = 2;
  } else if((b & 0xF8u) == 0xF0u) { /* 11110xxx */
    fb_ctx.utf8_partial = b & 0x07u;
    fb_ctx.utf8_rem     = 3;
  } else {
    return false;
  }
  return true;
}

static void feed_utf8(u8 b)
{
  if(fb_ctx.utf8_rem == 0) {
    if(b < ' ' || b == 0x7F) {
      handle_control(b);
      return;
    }
    if(b < 0x80u) {
      emit_ascii(b);
      return;
    }
    if(!utf8_try_start(b))
      put_cp_at_cursor((u32)'?');
    return;
  }
  if((b & 0xC0u) != 0x80u) {
    /* Cut sequence: this byte starts something else. */
    fb_ctx.utf8_rem = 0;
    put_cp_at_cursor((u32)'?');
    feed_utf8(b);
    return;
  }
  fb_ctx.utf8_partial = (fb_ctx.utf8_partial << 6) | (b & 0x3Fu);
  fb_ctx.utf8_rem--;
  if(fb_ctx.utf8_rem == 0) {
    u32 cp = fb_ctx.utf8_partial;
    put_cp_at_cursor((cp <= 0x10FFFFu) ? cp : (u32)'?');
  }
}

/** @brief Byte after ESC. The sequences that we do not know are dropped. */
static void feed_byte_esc(u8 b)
{
  if(b == '[') {
    fb_ctx.esc_state = ESC_CSI;
    fb_ctx.esc_len   = 0;
    return;
  }
  if(b == '7') {
    fb_ctx.saved_cx  = fb_ctx.cx;
    fb_ctx.saved_cy  = fb_ctx.cy;
    fb_ctx.esc_state = ESC_NONE;
    return;
  }
  if(b == '8') {
    fb_ctx.cx        = fb_ctx.saved_cx;
    fb_ctx.cy        = fb_ctx.saved_cy;
    fb_ctx.esc_state = ESC_NONE;
    return;
  }
  if(b == 'M') {
    if(fb_ctx.cy == fb_ctx.scroll_top)
      move_rows(fb_ctx.scroll_top, fb_ctx.scroll_bot, 1);
    else if(fb_ctx.cy > 0)
      fb_ctx.cy--;
    fb_ctx.esc_state = ESC_NONE;
    return;
  }
  if(b == '(' || b == ')') {
    fb_ctx.esc_state = ESC_CHARSET;
    return;
  }
  fb_ctx.esc_state = ESC_NONE;
}

/** @brief Byte of a CSI sequence: the first that is not a parameter ends it. */
static void feed_byte_csi(u8 b)
{
  bool is_param = ((b >= '0' && b <= '9') || b == ';' || b == '?');
  if(fb_ctx.esc_len < (u8)(sizeof fb_ctx.esc_buf - 1))
    fb_ctx.esc_buf[fb_ctx.esc_len++] = (char)b;
  if(is_param)
    return;
  handle_csi();
  fb_ctx.esc_state = ESC_NONE;
}

/** @brief Byte after ESC ( or ESC ): 0 is DEC Special Graphics. */
static void feed_byte_charset(u8 b)
{
  if(b == '0')
    fb_ctx.g0_acs = 1;
  else if(b == 'B' || b == 'A' || b == 'U' || b == '1' || b == '2')
    fb_ctx.g0_acs = 0;
  fb_ctx.esc_state = ESC_NONE;
}

void feed_byte(u8 b)
{
  switch(fb_ctx.esc_state) {
  case ESC_SEEN:
    feed_byte_esc(b);
    return;
  case ESC_CSI:
    feed_byte_csi(b);
    return;
  case ESC_CHARSET:
    feed_byte_charset(b);
    return;
  default:
    break;
  }
  if(b == 0x1B) {
    fb_ctx.esc_state = ESC_SEEN;
    fb_ctx.utf8_rem  = 0;
    return;
  }
  feed_utf8(b);
}
