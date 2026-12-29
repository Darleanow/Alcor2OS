/**
 * @file
 * @brief Document pad, status bar and command panel.
 */

#include <fleed/Ui.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>

namespace fleed {

namespace {

/** Horizontal headroom (columns) reserved past the longest line so a few
 *  inserts at end-of-line don't force a pad resize. */
constexpr int kPadWidthPad = 16;

/** Minimum virtual pad rows / cols at creation time — avoids one resize on
 *  the first redraw for typical small files. */
constexpr int kPadMinRows = 32;
constexpr int kPadMinCols = 80;

} /* namespace */

Ui::~Ui()
{
  shutdown();
}

bool Ui::init(const std::string &header)
{
  const char *term = std::getenv("TERM");
  if(!term || !term[0])
    term = "xterm-256color";

  (void)std::setvbuf(stdout, nullptr, _IONBF, 0);

  m_scr = newterm(term, stdout, stdin);
  if(!m_scr)
    return false;
  set_term(m_scr);
  typeahead(-1);
  // Escape also starts the terminal sequences for navigation keys.
  set_escdelay(40);

  if(spz_init() != 0) {
    shutdown();
    return false;
  }

  int rows = 0, cols = 0;
  getmaxyx(stdscr, rows, cols);

  /* Reserve the bottom row for the status bar. */
  const spz_rect_t outer = {0, 0, rows - 1, cols};
  const spz_rect_t virt  = {
      0, 0, std::max(kPadMinRows, rows), std::max(kPadMinCols, cols)
  };
  m_pad = spz_pad_new(outer, virt, header.c_str(), SPZ_BORDER_SINGLE);
  if(!m_pad) {
    shutdown();
    return false;
  }
  keypad(spz_pad_buffer(m_pad), TRUE);

  return true;
}

void Ui::shutdown()
{
  if(m_pad) {
    spz_pad_del(m_pad);
    m_pad = nullptr;
  }
  if(m_scr) {
    curs_set(1);
    clear();
    wrefresh(stdscr);
    spz_shutdown();
    endwin();
    /* endwin leaves the cursor on the last row. */
    (void)std::fputs("\033[H", stdout);
    delscreen(m_scr);
    m_scr = nullptr;
  }
}

std::optional<KeyAction> Ui::pollAction(Mode mode)
{
  spz_event_t event {};
  if(spz_poll(spz_pad_buffer(m_pad), &event) < 0)
    return std::nullopt;
  return classify(event, mode);
}

void Ui::ensurePadSize(const Buffer &buffer)
{
  size_t longest = 0;
  for(size_t i = 0; i < buffer.lineCount(); ++i)
    longest = std::max(longest, buffer.line(i).size());

  m_gutter_width =
      std::max(kGutterMin, std::to_string(buffer.lineCount()).size() + 1);
  const int rows = static_cast<int>(buffer.lineCount()) + 1;
  const int cols = static_cast<int>(longest + m_gutter_width) + kPadWidthPad;
  spz_pad_resize(m_pad, rows, cols);
}

void Ui::redraw(const Buffer &buffer)
{
  ensurePadSize(buffer);
  werase(spz_pad_buffer(m_pad));
  for(size_t i = 0; i < buffer.lineCount(); ++i)
    paintLine(buffer, i);
}

void Ui::redrawLine(const Buffer &buffer, size_t line_idx)
{
  WINDOW   *body = spz_pad_buffer(m_pad);
  const int width =
      static_cast<int>(buffer.line(line_idx).size() + m_gutter_width);
  if(width >= getmaxx(body))
    spz_pad_resize(m_pad, getmaxy(body), width + kPadWidthPad);

  wmove(body, static_cast<int>(line_idx), 0);
  wclrtoeol(body);
  paintLine(buffer, line_idx);
}

void Ui::paintLine(const Buffer &buffer, size_t line_idx)
{
  WINDOW *body = spz_pad_buffer(m_pad);
  mvwaddstr(body, static_cast<int>(line_idx), 0, gutterCell(line_idx).c_str());
  waddstr(body, buffer.line(line_idx).c_str());
}

std::string Ui::gutterCell(size_t line_idx) const
{
  const auto number = std::to_string(line_idx + 1);
  return std::string(m_gutter_width - number.size() - 1, ' ') + number + ' ';
}

void Ui::refresh(const Buffer &buffer, Mode mode, const char *status)
{
  const auto pos = buffer.cursor();
  char       location[48];
  if(std::snprintf(
         location, sizeof(location), "L:%zu C:%zu", pos.y + 1, pos.x + 1
     ) < 0)
    location[0] = 0;
  spz_bar_t bar = {
      "INSERT", status ? status : location, "Esc normal", SPZ_STYLE_STATUS
  };
  if(mode == Mode::Normal) {
    bar.left  = "NORMAL";
    bar.right = "Space commands   Esc insert";
  } else if(mode == Mode::Commands) {
    bar.left  = "COMMANDS";
    bar.right = "Esc cancel";
  }
  curs_set(mode == Mode::Commands ? 0 : 1);
  spz_statusbar(&bar);
  spz_pad_set_cursor(
      m_pad, static_cast<int>(pos.y), static_cast<int>(pos.x + m_gutter_width)
  );
  spz_pad_refresh(m_pad);
  if(mode == Mode::Commands)
    showCommands();
}

void Ui::showCommands()
{
  constexpr int height = std::size(commands) + 2;
  const int     width  = std::min(COLS, 32);
  /* Leave the bottom border and status bar visible. */
  const int top = std::max(0, LINES - height - 2);
  const std::unique_ptr<WINDOW, decltype(&delwin)> window(
      newwin(height, width, top, (COLS - width) / 2), &delwin
  );
  auto *panel = window.get();
  if(!panel)
    return;

  box(panel, 0, 0);
  spz_label(panel, 0, 2, " Commands ", SPZ_STYLE_TITLE);
  int row = 1;
  for(const auto &binding : commands) {
    char key[] = {binding.key, 0};
    spz_label(panel, row, 2, key, SPZ_STYLE_ACCENT);
    spz_label(panel, row, 6, binding.label, SPZ_STYLE_NORMAL);
    ++row;
  }
  leaveok(panel, TRUE);
  wrefresh(panel);

  // The next pad refresh must repaint the cells covered by the panel.
  touchwin(spz_pad_buffer(m_pad));
}

} /* namespace fleed */
