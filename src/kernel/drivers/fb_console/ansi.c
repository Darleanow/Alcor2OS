/**
 * @file src/kernel/drivers/fb_console/ansi.c
 * @brief ANSI/CSI escape parser and UTF-8 decoder of the framebuffer console.
 *
 * The entry point @ref feed_byte is the state machine: bytes coming from
 * @ref fb_console_write_raw pass through the ANSI ESC/CSI / G0-charset
 * states before falling through to UTF-8 decoding and finally
 * @ref put_cp_at_cursor.
 */

#include <alcor2/types.h>
#include <kernel/drivers/fb_console/internal.h>

/**
 * @brief Translate a DEC ACS (Special Graphics) printable ASCII byte to its
 * Unicode equivalent.
 *
 * Active only while @c ESC @c ( @c 0 has selected G0=ACS. The kernel's Latin-1
 * bitmap lacks most of these glyphs; the userspace atlas provides them when
 * loaded. Unrecognised bytes pass through unchanged so ncurses falling back
 * to ACS still draws plain text where a translation isn't defined.
 *
 * @param b  Input byte in the printable ASCII range.
 * @return Translated codepoint, or @p b unchanged when no mapping exists.
 */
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

/**
 * @brief Apply one C0 control character to the cursor/grid state.
 *
 * LF, CR, BS and HT are honoured, the others (BEL...) are dropped.
 *
 * @param b  Control byte (< 0x20 or 0x7F).
 */
static void handle_control(u8 b)
{
  switch(b) {
  case '\n':
    fb_ctx.cx = 0;
    fb_ctx.cy++;
    if(fb_ctx.cy >= fb_ctx.rows) {
      scroll_one();
      fb_ctx.cy = fb_ctx.rows - 1;
    }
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

/** @brief First byte remapped by the DEC Special Graphics set. */
#define ACS_FIRST 0x60u

/**
 * @brief Emit a single ASCII byte to the cursor, applying DEC ACS translation
 *        when the G0 set is the special-graphics one.
 *
 * @param b  Byte in the 0x20..0x7E printable range.
 */
static void emit_ascii(u8 b)
{
  if(fb_ctx.g0_acs && b >= ACS_FIRST) {
    put_cp_at_cursor(acs_to_unicode(b));
    return;
  }
  put_cp_at_cursor((u32)b);
}

/**
 * @brief Start a multi-byte UTF-8 sequence.
 *
 * @param b  Byte >= 0x80.
 * @return @c false if @p b is not a lead byte.
 */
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

/**
 * @brief Stream one byte through the UTF-8 decoder; emit a codepoint when a
 *        sequence completes.
 *
 * Self-restarting on broken sequences (stray continuation, invalid lead): emits
 * a @c ? and replays the offending byte fresh. ANSI/CSI sequences are stripped
 * upstream by
 * @ref feed_byte so this only ever sees printable / control bytes.
 *
 * @param b  Input byte.
 */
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
    /* Broken sequence; recover by replaying this byte fresh. */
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

/**
 * @brief Handle one byte while the parser is in the @c ESC-was-just-seen state.
 *
 * Recognises the next byte's role (CSI introducer, DEC save/restore, charset
 * designator) and transitions or commits accordingly. Unrecognised bytes drop
 * back to normal so a stray escape (DECKPAM @c =, DECKPNM @c >, etc.) does not
 * poison subsequent output.
 *
 * @param b  Byte following ESC.
 */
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
    if(fb_ctx.cy <= fb_ctx.scroll_top)
      scroll_region_down();
    else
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

/**
 * @brief Handle one byte while the parser is accumulating a CSI sequence.
 *
 * Parameter bytes (digits, @c;, @c ?) append to @c esc_buf; anything else is
 * the final byte, which gets appended too and triggers @ref handle_csi.
 * Overlong sequences are truncated.
 *
 * @param b  Byte received inside the CSI sequence.
 */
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

/**
 * @brief Handle one byte while the parser is waiting for a G0 charset
 *        designator after @c ESC@c (/@c ).
 *
 * Only @c 0 (DEC Special Graphics) and the @c B/A/U/1/2 family (US ASCII / UK /
 * line-drawing reset) are recognised; any other byte still exits the state.
 *
 * @param b  Designator byte.
 */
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
