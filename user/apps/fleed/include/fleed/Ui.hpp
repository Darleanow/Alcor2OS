/**
 * @file
 * @brief Terminal input and rendering through Spazer and ncurses.
 */
#pragma once

#include <fleed/Buffer.hpp>
#include <fleed/Input.hpp>

#include <optional>
#include <string>

namespace fleed {

/**
 * @brief Own the ncurses screen and the scrollable document pad.
 *
 * Call @ref init before reading input or painting. Use @ref redraw after
 * loading a document or changing the line count. For an edit confined to
 * one row, use @ref redrawLine. Finish either operation with @ref refresh.
 * Cursor movement alone only needs @ref refresh.
 */
class Ui
{
public:
  /** @brief Construct an inactive view without touching the terminal. */
  Ui() = default;
  /** @brief Restore the terminal if the session is still active. */
  ~Ui();

  Ui(const Ui &)            = delete;
  Ui &operator=(const Ui &) = delete;

  /**
   * @brief Bring up ncurses and create the editor pad.
   * @param header  Title shown in the top border.
   * @return @c true on success, @c false if the terminal or pad could not be
   *         created (the UI is then fully torn down).
   */
  [[nodiscard]] bool init(const std::string &header);

  /**
   * @brief Clear the editor and return the shell cursor to the top left.
   * Safe to call again after shutdown or a failed @ref init.
   */
  void shutdown();

  /**
   * @brief Block until one decoded event is available.
   * @param mode  Keyboard mode used to classify the event.
   * @return An action, including @ref Command::None for ignored events.
   *         Only a failed read returns @c std::nullopt.
   */
  [[nodiscard]] std::optional<KeyAction> pollAction(Mode mode);

  /**
   * @brief Repaint the whole buffer into the pad without refreshing.
   *
   * Resizes the pad if the buffer has grown taller or wider than the current
   * virtual size.
   *
   * @param buffer  Buffer to project into the pad.
   */
  void redraw(const Buffer &buffer);

  /**
   * @brief Repaint a single line in the pad without refreshing.
   *
   * @pre The line count is unchanged since the last @ref redraw.
   * A split or join shifts subsequent rows and can change the gutter width.
   *
   * @param buffer    Buffer to read line content from.
   * @param line_idx  Zero-based row in the document, before scrolling.
   */
  void redrawLine(const Buffer &buffer, size_t line_idx);

  /**
   * @brief Display pending edits and bring the cursor into view.
   *
   * Repaint the status bar with the current cursor position and mode hints.
   * In command mode, draw the panel over the refreshed pad.
   *
   * @param buffer  Buffer providing the cursor position and content size.
   * @param mode    Active mode controlling the hints and cursor visibility.
   * @param status  Message for this refresh only. Pass @c nullptr to show
   *                the one-based line number and byte column.
   */
  void refresh(const Buffer &buffer, Mode mode, const char *status = nullptr);

private:
  /**
   * @brief Draw the shortcuts from @ref commands above the bottom border.
   *
   * The next pad refresh restores the cells beneath the panel.
   */
  void showCommands();

  /** Minimum gutter width: one digit plus a trailing separator space. Grows
   *  in @ref ensurePadSize once the line count needs more digits. */
  static constexpr size_t kGutterMin = 2;

  /**
   * @brief Ensure the pad is large enough to host all lines and the
   *        longest line of @p buffer on a full redraw.
   *
   * @param buffer  Source buffer for sizing.
   */
  void ensurePadSize(const Buffer &buffer);

  /** @brief Paint one line and its gutter into an already sized pad. */
  void paintLine(const Buffer &buffer, size_t line_idx);

  /**
   * @brief Render a right-aligned, padded 1-based line number for the gutter.
   *
   * The returned string is exactly @ref m_gutter_width columns wide so the
   * buffer text following it lines up across every row.
   *
   * @param line_idx  Absolute 0-based line index in the buffer.
   * @return The line number followed by a space, padded on the left.
   */
  std::string gutterCell(size_t line_idx) const;

  SCREEN     *m_scr          = nullptr;
  spz_pad_t  *m_pad          = nullptr;
  size_t      m_gutter_width = kGutterMin;
};

} /* namespace fleed */
