#include <fleed/Buffer.hpp>
#include <fleed/Input.hpp>

#include <cassert>
#include <fstream>
#include <stdexcept>

namespace {

using namespace fleed;

void editing()
{
  Buffer buffer;
  assert(buffer.empty());
  assert(!buffer.popBack());
  buffer.insert("abcd");
  buffer.setCursorPos(1, 0);
  buffer.newLine();
  assert(buffer.line(0) == "a");
  assert(buffer.line(1) == "bcd");
  buffer.cursorMoveLineEnd();
  buffer.cursorMoveUp();
  assert(buffer.cursor().x == 1);
  buffer.cursorMoveRight();
  assert(buffer.cursor().y == 1 && buffer.cursor().x == 0);
  assert(buffer.popBack());
  assert(buffer.lineCount() == 1 && buffer.line(0) == "abcd");
  assert(buffer.cursor().x == 1);
  buffer.tabulate();
  assert(buffer.line(0) == "a    bcd");
  buffer.setCursorPos(100, 100);
  assert(buffer.cursor().y == 0 && buffer.cursor().x == 8);
}

void accents()
{
  Buffer buffer;
  buffer.insert("\xc3\xa9t\xc3\xa9"); // 3 characters, 5 bytes
  assert(buffer.column() == 3);
  buffer.cursorMoveLeft();
  assert(buffer.cursor().x == 3 && buffer.column() == 2);
  buffer.cursorMoveLeft();
  buffer.cursorMoveLeft();
  assert(buffer.cursor().x == 0);
  buffer.cursorMoveRight();
  assert(buffer.cursor().x == 2);
  assert(buffer.popBack());
  assert(buffer.line(0) == "t\xc3\xa9");
  buffer.setCursorPos(2, 0); // in the middle of the last one
  assert(buffer.cursor().x == 1);
}

void cursorLimits()
{
  Buffer buffer;
  buffer.cursorMoveUp();
  buffer.cursorMoveLeft();
  assert(buffer.cursor().x == 0 && buffer.cursor().y == 0);
  buffer.insert("first");
  buffer.newLine();
  buffer.newLine();
  buffer.insert("last");
  buffer.cursorMoveDown();
  buffer.cursorMoveRight();
  assert(buffer.cursor().x == 4 && buffer.cursor().y == 2);
  buffer.cursorMoveLineStart();
  buffer.cursorMoveLeft();
  assert(buffer.cursor().y == 1 && buffer.cursor().x == 0);
  buffer.cursorMoveLeft();
  buffer.cursorMoveLeft();
  assert(buffer.cursor().y == 0 && buffer.cursor().x == 4);
  buffer.cursorMoveRight();
  assert(buffer.cursor().x == 5);
  buffer.cursorMoveDown();
  assert(buffer.cursor().y == 1 && buffer.cursor().x == 0);

  try {
    buffer.line(buffer.lineCount());
  } catch(const std::out_of_range &) {
    return;
  }
  assert(false && "line past the end must throw");
}

void splitAtEdges()
{
  Buffer buffer;
  buffer.insert("test");
  buffer.cursorMoveLineStart();
  buffer.newLine();
  assert(buffer.line(0).empty() && buffer.line(1) == "test");
  assert(buffer.popBack());
  buffer.cursorMoveLineEnd();
  buffer.newLine();
  assert(buffer.line(0) == "test" && buffer.line(1).empty());
  assert(buffer.popBack());
  assert(buffer.cursor().x == 4 && buffer.lineCount() == 1);
}

void fileRoundTrip(const std::filesystem::path &path)
{
  Buffer buffer;
  std::ofstream(path) << "first\nsecond\n";
  assert(buffer.load(path));
  assert(buffer.lineCount() == 2);
  buffer.cursorMoveDown();
  assert(!buffer.load(path / "missing"));
  assert(buffer.cursor().y == 1 && buffer.line(1) == "second");
  std::ofstream(path) << "text";
  assert(buffer.load(path));
  assert(buffer.cursor().y == 0 && buffer.lineCount() == 1);
  buffer.cursorMoveLineEnd();
  assert(buffer.popBack());
  assert(buffer.popBack());
  assert(buffer.save(path));
  std::ifstream saved(path);
  std::string   line;
  assert(std::getline(saved, line) && line == "te");
  assert(!saved.eof());
  assert(saved.peek() == EOF);
  saved.close();
  std::ofstream(path).close();
  assert(buffer.load(path) && buffer.empty());
}

void fileContents(const std::filesystem::path &path)
{
  Buffer buffer;
  assert(buffer.save(path));
  assert(std::filesystem::file_size(path) == 1);
  assert(std::ifstream(path).get() == '\n');

  const std::string bytes("a\0b", 3);
  buffer.insert(bytes);
  buffer.newLine();
  buffer.newLine();
  buffer.insert("end");
  assert(buffer.save(path));
  assert(buffer.load(path));
  assert(buffer.lineCount() == 3);
  assert(buffer.line(0) == bytes && buffer.line(1).empty());
  assert(buffer.line(2) == "end");
}

void fileErrors(const std::filesystem::path &path)
{
  Buffer buffer;
  buffer.insert("keep");
  assert(!buffer.save(path / "missing"));
  assert(!buffer.load(path.parent_path()));
#ifdef __linux__
  // Opening /dev/full succeeds. The buffered write fails on flush or close.
  if(std::filesystem::exists("/dev/full"))
    assert(!buffer.save("/dev/full"));
#endif
  assert(buffer.line(0) == "keep" && buffer.cursor().x == 4);
}

void navigationKeys()
{
  spz_event_t event {};
  assert(classify(event, Mode::Insert).cmd == Command::None);
  event.kind       = SPZ_EV_KEY;
  const auto check = [&](spz_key_kind_t key, Command expected) {
    event.key.kind = key;
    assert(classify(event, Mode::Normal).cmd == expected);
    assert(classify(event, Mode::Insert).cmd == expected);
    assert(classify(event, Mode::Commands).cmd == Command::None);
  };
  check(SPZ_KEY_UP, Command::ArrowUp);
  check(SPZ_KEY_DOWN, Command::ArrowDown);
  check(SPZ_KEY_LEFT, Command::ArrowLeft);
  check(SPZ_KEY_RIGHT, Command::ArrowRight);
  check(SPZ_KEY_HOME, Command::Home);
  check(SPZ_KEY_END, Command::End);
  check(SPZ_KEY_F1, Command::None);
}

void editingKeys()
{
  spz_event_t event {};
  event.kind       = SPZ_EV_KEY;
  const auto check = [&](spz_key_kind_t key, Command expected) {
    event.key.kind = key;
    assert(classify(event, Mode::Insert).cmd == expected);
    assert(classify(event, Mode::Normal).cmd == Command::None);
    assert(classify(event, Mode::Commands).cmd == Command::None);
  };
  check(SPZ_KEY_TAB, Command::Tab);
  check(SPZ_KEY_ENTER, Command::Enter);
  check(SPZ_KEY_BACKSPACE, Command::Backspace);
  event.key.ch = L'\x01';
  check(SPZ_KEY_CHAR, Command::None);
}

void bindings()
{
  spz_event_t event {};
  event.kind       = SPZ_EV_KEY;
  event.key.kind   = SPZ_KEY_CHAR;
  event.key.ch     = L' ';
  const auto space = classify(event, Mode::Insert);
  assert(space.cmd == Command::Insert && space.data == L' ');
  assert(classify(event, Mode::Normal).cmd == Command::OpenCommands);
  for(const auto &binding : commands) {
    event.key.ch = binding.key;
    assert(classify(event, Mode::Commands).cmd == binding.command);
    assert(classify(event, Mode::Insert).cmd == Command::Insert);
    assert(classify(event, Mode::Normal).cmd == Command::None);
  }
  event.key.kind = SPZ_KEY_ESCAPE;
  assert(classify(event, Mode::Insert).cmd == Command::ToggleMode);
  assert(classify(event, Mode::Normal).cmd == Command::ToggleMode);
  assert(classify(event, Mode::Commands).cmd == Command::CloseCommands);
}

} // namespace

// An exception that escapes fails the test.
// NOLINTNEXTLINE(bugprone-exception-escape)
int main(int argc, char **argv)
{
  assert(argc == 2);
  editing();
  accents();
  cursorLimits();
  splitAtEdges();
  fileRoundTrip(argv[1]);
  fileContents(argv[1]);
  fileErrors(argv[1]);
  navigationKeys();
  editingKeys();
  bindings();
}
