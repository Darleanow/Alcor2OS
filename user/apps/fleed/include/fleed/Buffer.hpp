/**
 * @file
 * @brief Document storage and byte-based cursor movement.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fleed {

/** @brief Cursor position in the buffer. */
struct Cursor
{
  size_t y = 0; /**< Line index, 0-based. */
  size_t x = 0; /**< Byte offset inside the line, 0-based. */
};

/**
 * @brief Editable lines and the cursor positioned between bytes.
 *
 * A document always has at least one line. Each string holds the bytes
 * between line feeds. The cursor may sit just past the last byte, so a
 * line of length N has N + 1 insertion positions.
 *
 * @note Horizontal movement and deletion work on whole UTF-8 characters, the
 * cursor is never inside one.
 */
class Buffer
{
public:
  /**
   * @brief Load a file's contents into the buffer.
   *
   * On success the cursor returns to the start of the first line.
   * A final line feed terminates the last line without adding a blank row.
   *
   * @param path  File to read.
   * @return      @c true on success; @c false if the file cannot be read.
   *              On failure the previous contents and cursor are preserved.
   */
  [[nodiscard]] bool load(const std::filesystem::path &path);

  /**
   * @brief Write the buffer back to disk, overwriting the target file.
   *
   * Each line ends with a line feed, even if the input lacked a final one.
   * Saving an empty document writes a single line feed.
   *
   * @warning Opening the destination truncates it. A write or close error
   * can leave a partial file. The in-memory document stays intact.
   *
   * @param path  Destination file.
   * @return      @c true on success, @c false on any I/O error.
   */
  [[nodiscard]] bool save(const std::filesystem::path &path) const;

  /**
   * @brief Insert @p text at the cursor and advance the cursor past it.
   *
   * @param text  Bytes to copy into the current line. The buffer takes no
   *              ownership of the view.
   * @pre @p text contains no line feed. Use @ref newLine to split a line.
   */
  void insert(std::string_view text);

  /**
   * @brief Split the current line at the cursor and move the cursor to the
   *        start of the new line below.
   */
  void newLine();

  /**
   * @brief Delete the previous character. At column zero, join this line
   *        to the previous one and leave the cursor at the join.
   *
   * @return @c true if anything was removed; @c false when the cursor was
   *         already at the very start of the document.
   */
  bool popBack();

  /**
   * @brief Read-only access to one line.
   *
   * @param row  Zero-based line index.
   * @return A reference to the stored bytes. Reacquire it after edits
   *         that insert or remove lines, or after a successful load.
   * @throws std::out_of_range if @p row is outside the document.
   */
  const std::string &line(size_t row) const;

  /** @brief Total line count. */
  [[nodiscard]] size_t lineCount() const noexcept
  {
    return m_text.size();
  }

  /** @brief @c true if the document contains only one empty line. */
  [[nodiscard]] bool empty() const noexcept
  {
    return lineCount() == 1 && m_text.front().empty();
  }

  /** @brief Current cursor position. */
  [[nodiscard]] Cursor cursor() const noexcept
  {
    return m_cursor;
  }

  /** @brief Characters before the cursor in its line. */
  [[nodiscard]] size_t column() const;

  /**
   * @brief Move to the requested row, then clamp the offset to its length.
   *
   * Rows past the end of the document select the last line.
   *
   * @param x  Byte offset inside the target line.
   * @param y  Line index.
   */
  void setCursorPos(size_t x, size_t y);

  /** @brief Move the cursor one line up, clamping the column if needed. */
  void cursorMoveUp();
  /** @brief Move the cursor one line down, clamping the column if needed. */
  void cursorMoveDown();
  /** @brief Move the cursor one character left, wrapping to the previous line.
   */
  void cursorMoveLeft();
  /** @brief Move the cursor one character right, wrapping to the next line. */
  void cursorMoveRight();
  /** @brief Move the cursor to the first byte of the current line. */
  void cursorMoveLineStart();
  /** @brief Move the cursor past the last byte of the current line. */
  void cursorMoveLineEnd();

  /** @brief Insert four spaces at the cursor. */
  void tabulate();

private:
  /** @brief Line containing the cursor. */
  std::string &currentLine()
  {
    return m_text[m_cursor.y];
  }

  std::vector<std::string> m_text {""};
  Cursor                   m_cursor;
};

} /* namespace fleed */
