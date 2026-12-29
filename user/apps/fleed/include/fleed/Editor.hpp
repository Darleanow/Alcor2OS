/**
 * @file
 * @brief Fleed editing session and command dispatch.
 */
#pragma once

#include <fleed/Buffer.hpp>
#include <fleed/Ui.hpp>

#include <filesystem>

/**
 * @namespace fleed
 * @brief Terminal editor for Alcor2.
 *
 * Run @c fleed with the path of an existing file. The editor starts in
 * @ref Mode::Insert. Press Escape to navigate, then Space to open the
 * command panel. Press @c s to save or @c q to quit without saving.
 * Escape dismisses the panel. Press Escape again to resume typing.
 *
 * @see commands for adding shortcuts.
 *
 * @par Testing on the host
 * From @c user/apps/fleed, run @c make @c test with C++17, POSIX and
 * the ncursesw development files installed. The session tests use the
 * xterm-256color terminfo entry and a temporary directory per test.
 * Use @c test-unit for the buffer and key mapping tests, or @c test-ui
 * for sessions that exercise Spazer, ncurses and the editor together.
 */
namespace fleed {

/**
 * @brief One editing session bound to a single file.
 *
 * @ref run opens the file and starts the terminal session. Destroying
 * the editor restores the terminal, including after an input error.
 */
class Editor
{
public:
  /**
   * @brief Remember the file path until @ref run opens it.
   * @param path Path to the file the editor will load and save.
   */
  explicit Editor(std::filesystem::path path);

  /**
   * @brief Load the file, bring the UI up, and process keys until quit.
   *
   * A failed save leaves the session open and reports the error in the
   * status bar. Quitting discards unsaved edits without confirmation.
   *
   * @return Zero on quit, one on a file load, terminal setup or input error.
   */
  int run();

private:
  /**
   * @brief Apply an action and repaint the affected lines.
   * An unbound key leaves the panel open. A recognised shortcut returns
   * to normal mode before its handler runs.
   * @param action  Command and optional character from the input layer.
   * @return @c false when the user requests to quit.
   */
  bool execute(KeyAction action);

  /**
   * @brief Insert one codepoint into the buffer and update the display.
   * @param ch Wide character to encode in the current locale. Ignore it
   *           if conversion fails.
   */
  void                  insertChar(wchar_t ch);

  std::filesystem::path m_path;
  Mode                  m_mode = Mode::Insert;
  Buffer                m_buffer;
  Ui                    m_ui;
};

} /* namespace fleed */
