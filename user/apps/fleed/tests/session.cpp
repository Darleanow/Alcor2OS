#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace {

using namespace std::string_literals;
constexpr auto esc  = "\033";
constexpr auto save = " s";
constexpr auto quit = " q";

constexpr auto document = "document";

void           check(bool ok, const std::string &message)
{
  if(!ok)
    throw std::runtime_error(message);
}

void writeFile(const char *path, const std::string &text)
{
  std::ofstream out(path);
  out << text;
  out.close();
  check(out.good(), "Cannot write "s + path);
}

std::string readFile(const char *path)
{
  std::ifstream in(path);
  check(in.good(), "Cannot read "s + path);
  return {std::istreambuf_iterator<char>(in), {}};
}

std::string launch(
    const char *editor, const char *operand, const std::string &keys = {},
    int expected = 0, const char *term = "xterm-256color",
    const char *rows = "24"
)
{
  writeFile("keys", keys);
  const auto pid = fork();
  check(pid >= 0, "fork failed");
  if(pid == 0) {
    alarm(5);
    if(!std::freopen("keys", "r", stdin) ||
       !std::freopen("screen", "w", stdout) ||
       !std::freopen("errors", "w", stderr) || setenv("TERM", term, 1) ||
       setenv("LINES", rows, 1) || setenv("COLUMNS", "80", 1))
      _exit(126);
    execl(editor, editor, operand, static_cast<char *>(nullptr));
    _exit(127);
  }

  int status;
  while(waitpid(pid, &status, 0) < 0)
    check(errno == EINTR, "waitpid failed");
  check(WIFEXITED(status), "Editor timed out or received a signal");
  check(
      WEXITSTATUS(status) == expected, "Unexpected exit code "s +
                                           std::to_string(WEXITSTATUS(status)) +
                                           ": " + readFile("errors")
  );
  return readFile("screen");
}

void checkCursor(const std::string &screen)
{
  check(
      screen.size() >= 3 && screen.compare(screen.size() - 3, 3, "\033[H") == 0,
      "Cursor did not return home"
  );
}

void arguments(const char *editor)
{
  launch(editor, "--help");
  launch(editor, nullptr, {}, 1);
  launch(editor, "--unknown", {}, 1);
  launch(editor, document, {}, 1);
  check(
      readFile("errors").find("cannot read") != std::string::npos,
      "Missing read error"
  );
  check(!std::filesystem::exists(document), "Unexpected file creation");
}

void saveAndQuit(const char *editor)
{
  writeFile(document, "old contents\n");
  const auto keys = "sq \tX\177\r"s + esc + save + esc + "unsaved" + esc + quit;
  const auto screen = launch(editor, document, keys);
  check(screen.find("Commands") != std::string::npos, "Missing panel");
  check(screen.find("Saved") != std::string::npos, "Missing save feedback");
  check(
      readFile(document) == "sq     \nold contents\n", "Unexpected saved text"
  );
  checkCursor(screen);
}

void cancelPanel(const char *editor)
{
  writeFile(document, "");
  launch(editor, document, "\033 "s + esc + esc + "ok" + esc + save + quit);
  check(readFile(document) == "ok\n", "Insert mode did not resume");
}

void joinLines(const char *editor)
{
  writeFile(document, "abc\ndef\n");
  const auto keys = "\033OB\033OH\177\033OD\033OC\033OA\033OF!"s;
  launch(editor, document, keys + esc + save + quit);
  check(readFile(document) == "abcdef!\n", "Line join or navigation failed");
}

void growPad(const char *editor)
{
  std::string lines;
  for(int i = 0; i < 9; ++i)
    lines += "line\n";
  writeFile(document, lines);
  const std::string text(120, 'a');
  launch(editor, document, text + "\r" + esc + save + quit);
  check(readFile(document) == text + "\n" + lines, "Lost text on resize");
}

void inputFailure(const char *editor)
{
  writeFile(document, "original\n");
  launch(editor, document, "edit", 1);
  check(readFile(document) == "original\n", "Saved on input failure");
}

void unboundKey(const char *editor)
{
  writeFile(document, "");
  launch(editor, document, "\177text"s + esc + " ?s" + quit, 0, "");
  check(readFile(document) == "text\n", "Unknown key dismissed the panel");
}

void shortTerminal(const char *editor)
{
  writeFile(document, "");
  checkCursor(launch(editor, document, {}, 1, "xterm-256color", "3"));
  check(
      readFile("errors").find("failed to initialise UI") != std::string::npos,
      "Missing pad error"
  );
}

void invalidTerminal(const char *editor)
{
  writeFile(document, "");
  launch(editor, document, {}, 1, "fleed-invalid-terminal");
  check(
      readFile("errors").find("failed to initialise UI") != std::string::npos,
      "Missing terminal error"
  );
}

} /* namespace */

int main(int argc, char **argv)
{
  if(argc != 2)
    return 2;
  const auto editor = std::filesystem::absolute(argv[1]);
  const auto root   = std::filesystem::current_path();
  for(auto test :
      {arguments, saveAndQuit, cancelPanel, joinLines, growPad, inputFailure,
       unboundKey, shortTerminal, invalidTerminal}) {
    char dir[] = "/tmp/fleed-XXXXXX";
    if(!mkdtemp(dir))
      return 1;
    std::filesystem::current_path(dir);
    try {
      test(editor.c_str());
    } catch(const std::exception &error) {
      std::cerr << error.what() << " (files in " << dir << ")\n";
      return 1;
    }
    std::filesystem::current_path(root);
    std::filesystem::remove_all(dir);
  }
  std::cout << "Fleed session tests passed\n";
}
