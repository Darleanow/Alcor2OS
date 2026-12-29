/**
 * @file
 * @brief Keyboard modes, editor actions and command panel shortcuts.
 */
#pragma once

#include <cstdint>
#include <spazer/spazer.h>

namespace fleed {

/** @brief Keyboard mode used by @ref fleed::classify and the status bar. */
enum class Mode : std::uint8_t
{
  Insert,  /**< Type and edit text. Space inserts a literal space. */
  Normal,  /**< Navigate the buffer and open the command panel with Space. */
  Commands /**< Choose a command by key or cancel with Escape. */
};

/** @brief Editor-level operations that an event can request. */
enum class Command : std::uint8_t
{
  None,          /**< Unhandled event; the caller should ignore it. */
  ToggleMode,    /**< Switch between insert and normal mode. */
  OpenCommands,  /**< Show the command panel. */
  CloseCommands, /**< Return to normal mode without running a command. */
  Quit,          /**< Leave the editor without saving. */
  Save,          /**< Write the document to its original path. */
  Tab,           /**< Insert four spaces. */
  Backspace,     /**< Delete the byte before the cursor or join two lines. */
  Insert,     /**< Insert @c KeyAction::data into the buffer at the cursor. */
  ArrowUp,    /**< Move the cursor one row up. */
  ArrowDown,  /**< Move the cursor one row down. */
  ArrowLeft,  /**< Move the cursor one column left. */
  ArrowRight, /**< Move the cursor one column right. */
  Home,       /**< Move the cursor to the start of the current line. */
  End,        /**< Move the cursor to the end of the current line. */
  Enter       /**< Split the current line at the cursor. */
};

/** @brief One shortcut displayed in the command panel. */
struct Binding
{
  char        key;     /**< Character that selects the command. */
  const char *label;   /**< Text shown next to the key. */
  Command     command; /**< Action dispatched by the editor. */
};

/**
 * @brief Bindings shared by the command panel and @ref classify.
 *
 * Each entry supplies both the displayed label and the key accepted by
 * the panel. Keys are case-sensitive. The first matching entry wins.
 *
 * To add an operation, extend @ref Command, handle the new value in
 * @c Editor::execute and add its shortcut here. For example, the entry
 * @code{.cpp}
 * {'s', "Save", Command::Save}
 * @endcode
 * binds lowercase @c s while the panel is open. In insert mode the same
 * key types a literal @c s.
 */
inline constexpr Binding commands[] = {
    {'s', "Save", Command::Save},
    {'q', "Quit", Command::Quit},
};

/**
 * @brief Action returned by @ref classify for one input event.
 */
struct KeyAction
{
  Command cmd  = Command::None; /**< Command requested by the event. */
  wchar_t data = 0;             /**< Codepoint for @ref Command::Insert. */
};

/**
 * @brief Map a Spazer event to an action without changing editor state.
 *
 * @param ev    Event from @c spz_poll.
 * @param mode  Current editor mode. Escape cancels the command panel or
 *              toggles between normal and insert mode.
 * @return An action with @ref Command::None for unbound keys and non-key
 * events.
 */
[[nodiscard]] KeyAction classify(const spz_event_t &ev, Mode mode);

} /* namespace fleed */
