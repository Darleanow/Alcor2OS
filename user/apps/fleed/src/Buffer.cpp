/**
 * @file
 * @brief File I/O, line edits and cursor movement.
 */

#include <fleed/Buffer.hpp>

#include <algorithm>
#include <fstream>
#include <utility>

namespace fleed {

bool Buffer::load(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  if(!in)
    return false;

  std::vector<std::string> lines;
  for(std::string line; std::getline(in, line);)
    lines.push_back(line);
  if(in.bad() || !in.eof())
    return false;

  /* Keep one empty line so callers can assume lineCount() >= 1. */
  if(lines.empty())
    lines.emplace_back();
  m_text   = std::move(lines);
  m_cursor = {};
  return true;
}

bool Buffer::save(const std::filesystem::path &path) const
{
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if(!out)
    return false;

  for(const auto &line : m_text)
    out << line << '\n';
  out.close();
  return out.good();
}

void Buffer::insert(std::string_view text)
{
  currentLine().insert(m_cursor.x, text);
  m_cursor.x += text.size();
}

void Buffer::newLine()
{
  auto &line = currentLine();
  auto  tail = line.substr(m_cursor.x);
  line.erase(m_cursor.x);
  m_text.insert(
      m_text.begin() + static_cast<std::ptrdiff_t>(m_cursor.y + 1),
      std::move(tail)
  );
  ++m_cursor.y;
  m_cursor.x = 0;
}

bool Buffer::popBack()
{
  if(m_cursor.x > 0) {
    --m_cursor.x;
    currentLine().erase(m_cursor.x, 1);
    return true;
  }
  if(m_cursor.y == 0)
    return false;

  // Move first so the cursor stays at the join after appending the text.
  const auto row = m_cursor.y;
  cursorMoveLeft();
  currentLine() += m_text[row];
  m_text.erase(m_text.begin() + static_cast<std::ptrdiff_t>(row));
  return true;
}

const std::string &Buffer::line(size_t row) const
{
  return m_text.at(row);
}

void Buffer::setCursorPos(size_t x, size_t y)
{
  m_cursor.y = std::min(y, lineCount() - 1);
  m_cursor.x = std::min(x, currentLine().size());
}

void Buffer::cursorMoveUp()
{
  if(m_cursor.y > 0)
    setCursorPos(m_cursor.x, m_cursor.y - 1);
}

void Buffer::cursorMoveDown()
{
  setCursorPos(m_cursor.x, m_cursor.y + 1);
}

void Buffer::cursorMoveLeft()
{
  if(m_cursor.x > 0)
    --m_cursor.x;
  else if(m_cursor.y > 0) {
    --m_cursor.y;
    cursorMoveLineEnd();
  }
}

void Buffer::cursorMoveRight()
{
  if(m_cursor.x < currentLine().size())
    ++m_cursor.x;
  else if(m_cursor.y + 1 < lineCount()) {
    ++m_cursor.y;
    cursorMoveLineStart();
  }
}

void Buffer::cursorMoveLineStart()
{
  m_cursor.x = 0;
}

void Buffer::cursorMoveLineEnd()
{
  m_cursor.x = currentLine().size();
}

void Buffer::tabulate()
{
  insert("    ");
}

} /* namespace fleed */
