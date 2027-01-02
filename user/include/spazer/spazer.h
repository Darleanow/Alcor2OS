/**
 * @file spazer/spazer.h
 * @brief Spazer widgets and input handling for ncurses.
 *
 * Each handle from @c spz_*_new belongs to the caller, who frees it with
 * @c spz_*_del. Panels and pads show up on a refresh. Not thread-safe.
 */
#pragma once

#include <curses.h>
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#include <spazer/palette.h>

#ifdef __cplusplus
extern "C"
{
#endif

  enum
  {
    SPZ_PAIR_BORDER = 1,
    SPZ_PAIR_TITLE  = 2,
    SPZ_PAIR_TEXT   = 3,
    SPZ_PAIR_ACCENT = 4,
    SPZ_PAIR_SELECT = 5,
    SPZ_PAIR_DIM    = 6,
    SPZ_PAIR_STATUS = 7,
  };

  typedef enum
  {
    SPZ_STYLE_NORMAL = 0,
    SPZ_STYLE_TITLE  = 1,
    SPZ_STYLE_ACCENT = 2,
    SPZ_STYLE_DIM    = 3,
    SPZ_STYLE_SELECT = 4,
    SPZ_STYLE_STATUS = 5,
  } spz_style_t;

  typedef enum
  {
    SPZ_BORDER_NONE   = 0,
    SPZ_BORDER_SINGLE = 1,
    SPZ_BORDER_DOUBLE = 2,
    SPZ_BORDER_HEAVY  = 3,
  } spz_border_t;

  typedef struct
  {
    int y, x, rows, cols;
  } spz_rect_t;

  /**
   * @brief Set up the keyboard and the colours. Call initscr() before.
   * @return 0, or -1 without a screen.
   */
  int spz_init(void);

  /** @brief Forget spz_init(). The caller still calls endwin(). */
  void                   spz_shutdown(void);

  typedef struct spz_pad spz_pad_t;

  /**
   * @brief Create a panel whose body is a scrollable pad.
   *
   * The pad is an off-screen buffer of @p virt rows x cols; the panel body
   * acts as a viewport into it. Suitable for editors, log viewers, anything
   * larger than the on-screen body.
   *
   * @param outer   On-screen rectangle of the panel (frame + body).
   * @param virt    Virtual size of the underlying pad; @c virt.y / @c virt.x
   *                are ignored.
   * @param title   Border title, NULL for none.
   * @return        Heap-allocated handle, NULL on failure.
   */
  spz_pad_t *spz_pad_new(
      spz_rect_t outer, spz_rect_t virt, const char *title, spz_border_t b
  );

  /**
   * @brief Destroy a pad and free its windows.
   *
   * @param p  Pad to destroy. NULL is a no-op.
   */
  void spz_pad_del(spz_pad_t *p);

  /**
   * @brief Return the ncurses window used to draw into the pad.
   *
   * Owned by the pad; do not @c delwin it.
   *
   * @return   Pad @c WINDOW pointer, or NULL if @p p is NULL.
   */
  WINDOW *spz_pad_buffer(spz_pad_t *p);

  /**
   * @brief Set the cursor in pad-virtual coordinates and slide the viewport
   *        so the cursor stays visible.
   */
  void spz_pad_set_cursor(spz_pad_t *p, int row, int col);

  /** @brief Push pad viewport + frame to the screen. */
  void spz_pad_refresh(spz_pad_t *p);

  /**
   * @brief Grow the underlying pad.
   *
   * Each axis grows independently: a request that shrinks one dimension is
   * silently clamped to the current size on that axis so callers can compute
   * a desired @c (rows, cols) without first reading the current geometry.
   * To shrink a pad, destroy it and create a new one.
   *
   * @param virt_rows  Desired row count; clamped to >= current.
   * @param virt_cols  Desired column count; clamped to >= current.
   * @return           0 on success, -1 on allocation failure or invalid args.
   */
  int spz_pad_resize(spz_pad_t *p, int virt_rows, int virt_cols);

  typedef struct
  {
    const char *left;
    const char *center;
    const char *right;
    spz_style_t style;
  } spz_bar_t;

  /**
   * @brief Paint a one-row bar at the bottom of the screen.
   *
   * @param bar  Bar specification; NULL fields are skipped. Style defaults to
   *             @c SPZ_STYLE_STATUS if zero.
   */
  void spz_statusbar(const spz_bar_t *bar);

  /**
   * @brief Draw a styled label at @p (y, x) in @p win.
   *
   * @param text   UTF-8 text. NULL is a no-op.
   */
  void
      spz_label(WINDOW *win, int y, int x, const char *text, spz_style_t style);

  typedef enum
  {
    SPZ_EV_NONE   = 0,
    SPZ_EV_KEY    = 1,
    SPZ_EV_RESIZE = 2,
    SPZ_EV_MOUSE  = 3,
  } spz_event_kind_t;

  typedef enum
  {
    SPZ_KEY_NONE      = 0,
    SPZ_KEY_CHAR      = 1,
    SPZ_KEY_ENTER     = 2,
    SPZ_KEY_TAB       = 3,
    SPZ_KEY_BACKSPACE = 4,
    SPZ_KEY_ESCAPE    = 5,
    SPZ_KEY_UP        = 6,
    SPZ_KEY_DOWN      = 7,
    SPZ_KEY_LEFT      = 8,
    SPZ_KEY_RIGHT     = 9,
    SPZ_KEY_HOME      = 10,
    SPZ_KEY_END       = 11,
    SPZ_KEY_PAGE_UP   = 12,
    SPZ_KEY_PAGE_DOWN = 13,
    SPZ_KEY_DELETE    = 14,
    SPZ_KEY_F1        = 100,
    SPZ_KEY_F2        = 101,
    SPZ_KEY_F3        = 102,
    SPZ_KEY_F4        = 103,
    SPZ_KEY_F5        = 104,
    SPZ_KEY_F6        = 105,
    SPZ_KEY_F7        = 106,
    SPZ_KEY_F8        = 107,
    SPZ_KEY_F9        = 108,
    SPZ_KEY_F10       = 109,
    SPZ_KEY_F11       = 110,
    SPZ_KEY_F12       = 111,
  } spz_key_kind_t;

  typedef struct
  {
    spz_key_kind_t kind;
    wchar_t        ch;
    uint8_t        mods;
  } spz_key_t;

  typedef struct
  {
    int y, x;
    int button;
  } spz_mouse_t;

  typedef struct
  {
    spz_event_kind_t kind;
    union
    {
      spz_key_t   key;
      spz_mouse_t mouse;
    };
  } spz_event_t;

  /**
   * @brief Block on @p focus until one event is decoded.
   *
   * Enable @c keypad on the focused window before passing it as @p focus
   * so ncurses can decode arrow keys.
   *
   * @param focus  Focused window (drives @c wget_wch).
   * @param out    Filled with the decoded event on return.
   * @return       1 on event, 0 on timeout (currently never times out),
   *               -1 on error.
   */
  int spz_poll(WINDOW *focus, spz_event_t *out);

#ifdef __cplusplus
} /* extern "C" */
#endif
