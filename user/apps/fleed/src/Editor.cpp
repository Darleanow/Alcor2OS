/**
 * @file
 * @brief Command handlers and the input loop.
 */

#include <fleed/Editor.hpp>

#include <array>
#include <climits>
#include <cwchar>
#include <iostream>
#include <utility>

namespace fleed {

Editor::Editor(std::filesystem::path path) : m_path(std::move(path)) {}

int Editor::run()
{
  if(!m_buffer.load(m_path)) {
    std::cerr << "fleed: cannot read file\n";
    return 1;
  }

  if(!m_ui.init("Fleed " + m_path.filename().string())) {
    std::cerr << "fleed: failed to initialise UI\n";
    return 1;
  }
  m_ui.redraw(m_buffer);
  m_ui.refresh(m_buffer, m_mode);

  while(auto action = m_ui.pollAction(m_mode)) {
    if(!execute(*action))
      return 0;
  }
  return 1;
}

bool Editor::execute(KeyAction action)
{
  if(m_mode == Mode::Commands && action.cmd != Command::None)
    m_mode = Mode::Normal;

  const char *status = nullptr;
  switch(action.cmd) {
  case Command::Quit:
    return false;
  case Command::ToggleMode:
    m_mode = m_mode == Mode::Insert ? Mode::Normal : Mode::Insert;
    break;
  case Command::OpenCommands:
    m_mode = Mode::Commands;
    break;
  case Command::Save:
    status = m_buffer.save(m_path) ? "Saved" : "Save failed";
    break;
  case Command::Insert:
    insertChar(action.data);
    break;
  case Command::Backspace: {
    const auto row = m_buffer.cursor().y;
    if(!m_buffer.popBack())
      break;
    if(row == m_buffer.cursor().y)
      m_ui.redrawLine(m_buffer, row);
    else
      m_ui.redraw(m_buffer);
    break;
  }
  case Command::Enter:
    m_buffer.newLine();
    m_ui.redraw(m_buffer);
    break;
  case Command::Tab:
    m_buffer.tabulate();
    m_ui.redrawLine(m_buffer, m_buffer.cursor().y);
    break;
  case Command::ArrowUp:
    m_buffer.cursorMoveUp();
    break;
  case Command::ArrowDown:
    m_buffer.cursorMoveDown();
    break;
  case Command::ArrowLeft:
    m_buffer.cursorMoveLeft();
    break;
  case Command::ArrowRight:
    m_buffer.cursorMoveRight();
    break;
  case Command::Home:
    m_buffer.cursorMoveLineStart();
    break;
  case Command::End:
    m_buffer.cursorMoveLineEnd();
    break;
  case Command::None:
    return true;
  case Command::CloseCommands:
    break;
  }
  m_ui.refresh(m_buffer, m_mode, status);
  return true;
}

void Editor::insertChar(wchar_t ch)
{
  std::array<char, MB_LEN_MAX> mb {};
  std::mbstate_t               st {};
  std::size_t                  n = std::wcrtomb(mb.data(), ch, &st);
  if(n == static_cast<std::size_t>(-1))
    return;
  m_buffer.insert({mb.data(), n});
  m_ui.redrawLine(m_buffer, m_buffer.cursor().y);
}

} /* namespace fleed */
