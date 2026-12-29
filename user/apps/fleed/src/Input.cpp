/**
 * @file
 * @brief Key lookup for insert, normal and command modes.
 */

#include <fleed/Input.hpp>

#include <cwctype>

namespace fleed {

namespace {

/** Cursor keys work in both normal and insert mode. */
struct KeyBinding
{
  spz_key_kind_t key;
  Command        command;
};

constexpr KeyBinding navigation[] = {
    {SPZ_KEY_UP,    Command::ArrowUp   },
    {SPZ_KEY_DOWN,  Command::ArrowDown },
    {SPZ_KEY_LEFT,  Command::ArrowLeft },
    {SPZ_KEY_RIGHT, Command::ArrowRight},
    {SPZ_KEY_HOME,  Command::Home      },
    {SPZ_KEY_END,   Command::End       },
};

KeyAction panelAction(const spz_key_t &key)
{
  if(key.kind == SPZ_KEY_ESCAPE)
    return {Command::CloseCommands};
  if(key.kind != SPZ_KEY_CHAR)
    return {};

  for(const auto &binding : commands)
    if(key.ch == binding.key)
      return {binding.command};
  return {};
}

} /* namespace */

KeyAction classify(const spz_event_t &ev, Mode mode)
{
  if(ev.kind != SPZ_EV_KEY)
    return {};

  const auto &key = ev.key;
  if(mode == Mode::Commands)
    return panelAction(key);
  if(key.kind == SPZ_KEY_ESCAPE)
    return {Command::ToggleMode};

  for(const auto &[kind, command] : navigation)
    if(key.kind == kind)
      return {command};

  if(mode == Mode::Normal) {
    if(key.kind == SPZ_KEY_CHAR && key.ch == L' ')
      return {Command::OpenCommands};
    return {};
  }

  switch(key.kind) {
  case SPZ_KEY_BACKSPACE:
    return {Command::Backspace};
  case SPZ_KEY_TAB:
    return {Command::Tab};
  case SPZ_KEY_ENTER:
    return {Command::Enter};
  case SPZ_KEY_CHAR:
    if(std::iswprint(key.ch))
      return {Command::Insert, key.ch};
    break;
  default:
    break;
  }
  return {};
}

} /* namespace fleed */
