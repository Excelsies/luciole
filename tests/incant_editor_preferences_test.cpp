#include "config/settings.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <print>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
  // Whether a formatter for this pattern is one for a file of this name.
  bool fits(const std::string& pattern, const std::string& name) {
    const luciole::TextFormatters formatters{{.files = {pattern}, .command = {"cat"}, .onSave = false}};
    const std::vector<char> exact(name.begin(), name.end()); // so that a read past its end is seen
    return luciole::textFormatterFor(formatters, {exact.data(), exact.size()}) != nullptr;
  }

  // Every text of up to `length` of these characters.
  std::vector<std::string> texts(const std::vector<std::string>& characters, int length) {
    std::vector<std::string> out{""};
    for (std::size_t at = 0; length > 0; --length) {
      for (const auto end = out.size(); at < end; ++at) {
        for (const auto& character : characters) {
          out.push_back(out[at] + character);
        }
      }
    }
    return out;
  }

  // What is written to standard error meanwhile.
  std::string warningsOf(const std::function<void()>& run) {
    const luciole::test::TempFolder folder("luciole-warnings");
    const auto path = folder.path() / "errors";
    std::fflush(stderr);
    const int before = ::dup(STDERR_FILENO);
    const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    TEST_CHECK(before >= 0 && file >= 0 && ::dup2(file, STDERR_FILENO) >= 0);
    run();
    std::fflush(stderr);
    TEST_CHECK(::dup2(before, STDERR_FILENO) >= 0 && ::close(before) == 0 && ::close(file) == 0);
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  // * is any text and ? one character, as GLib has it for names that are UTF-8. A name can be any bytes, and one that
  // belongs to no character counts as one.
  void matchesNames() {
    int fitting = 0;
    for (const auto& pattern : texts({"a", "é", "*", "?"}, 4)) {
      for (const auto& name : texts({"a", "é", "b"}, 4)) {
        const bool expected = g_pattern_match_simple(pattern.c_str(), name.c_str()) != FALSE;
        fitting += expected ? 1 : 0;
        if (fits(pattern, name) != expected) {
          std::println("{} and {}: {} expected", pattern, name, expected);
          TEST_CHECK(false);
        }
      }
    }
    TEST_CHECK(fitting > 1000);
    TEST_CHECK(fits("*.?s", "caf\xE9.rs") && fits("caf?.rs", "caf\xE9.rs") && !fits("caf??.rs", "caf\xE9.rs"));
    TEST_CHECK(!fits("*.?s", "caf\xE9") && fits("*.?", "a.\xF0") && fits("?", "\xF0") && !fits("??", "\xF0"));
    TEST_CHECK(fits("??", "\xF0\x9F") && fits("*?*.txt", "\xFC\xFC.txt") && !fits("*a?", "aa\xE9\xE9"));
    // What a star leaves begins with a character, and not within one.
    TEST_CHECK(!fits("*???de", "語cde") && fits("*??de", "語cde") && !fits("*????de", "\xF0\x9F\x98\x80\u00E9cde"));
    TEST_CHECK(!fits("a*b*c", std::string(200, 'a') + "\xFF"));
    // It takes no longer than the two are long, whatever is in them.
    TEST_CHECK(!fits(std::string(50, '*') + "a*a*a*a*a*a*a*a*b", std::string(4000, 'a')));
  }
} // namespace

// The preferences for the Incant editor: off unless turned on, checked like every other value, and saved.
int main() {
  matchesNames();
  using P = luciole::BrowserPreference;
  const luciole::test::TempFolder folder("luciole-incant-preferences");
  const luciole::ConfigPaths paths{
      .base = folder.path() / "config.toml",
      .overrides = folder.path() / "settings.toml",
  };
  const auto write = [&](const char* text) { TEST_CHECK((std::ofstream(paths.base) << text).good()); };

  write("");
  luciole::ConfigService service(paths);
  TEST_CHECK(service.reload() && !service.settings().browser.workbench.incantEditor);
  TEST_CHECK(!service.settings().browser.workbench.completeWhileTyping);
  write("[browser]\nworkbench_incant_editor = true\n");
  TEST_CHECK(service.reload() && service.settings().browser.workbench.incantEditor);
  write("[browser]\nworkbench_complete_while_typing = true\n");
  TEST_CHECK(service.reload() && service.settings().browser.workbench.completeWhileTyping);

  // The user's formatters: none at first, and the whole list is refused when anything in it is wrong.
  TEST_CHECK(service.settings().browser.workbench.formatters.empty());
  write(
      "[browser]\n[[browser.workbench_formatters]]\nfiles = ['*.py', 'SConstruct']\ncommand = ['black', '-q', "
      "'-']\n[[browser.workbench_formatters]]\nfiles = ['*.json']\ncommand = ['/opt/f', '{file}']\non_save = true\n"
  );
  TEST_CHECK(service.reload());
  const luciole::TextFormatters formatters{
      {.files = {"*.py", "SConstruct"}, .command = {"black", "-q", "-"}, .onSave = false},
      {.files = {"*.json"}, .command = {"/opt/f", "{file}"}, .onSave = true},
  };
  TEST_CHECK(service.settings().browser.workbench.formatters == formatters);
  TEST_CHECK(luciole::textFormatterFor(formatters, "a.py") == formatters.data());
  TEST_CHECK(luciole::textFormatterFor(formatters, "SConstruct") == formatters.data());
  TEST_CHECK(luciole::textFormatterFor(formatters, "a.json") == &formatters[1]);
  TEST_CHECK(luciole::textFormatterFor(formatters, "a.pyc") == nullptr);
  for (const char* wrong :
       {"'black'", "[{ files = ['*.py'] }]", "[{ command = ['black'] }]", "[{ files = [], command = ['black'] }]",
        "[{ files = ['*'], command = [] }]", "[{ files = ['*'], command = [''] }]",
        "[{ files = ['*'], command = ['./black'] }]", "[{ files = ['*'], command = ['tools/black'] }]",
        "[{ files = ['*'], command = ['black'], on_save = 'yes' }]",
        "[{ files = ['*'], command = ['black'], onsave = true }]", "[{ files = '*', command = ['black'] }]",
        "[{ files = ['*'], command = 'black -q' }]"}) {
    write((std::string("[browser]\nworkbench_formatters = ") + wrong + "\n").c_str());
    const auto found = luciole::validateConfigFile(paths.base);
    TEST_CHECK(found.size() == 1 && found.front().key == "browser.workbench_formatters");
  }

  // Patterns as other programs have them are taken, with a warning for each that says why they do not fit.
  write(
      "[browser]\nworkbench_formatters = [{ files = ['src/*.rs', '*.{ts,tsx}', '*.[ch]', '*.py'], command = ['f'] }]\n"
  );
  const auto warned = warningsOf([&] {
    TEST_CHECK(luciole::validateConfigFile(paths.base).empty());
    TEST_CHECK(service.reload() && service.settings().browser.workbench.formatters.size() == 1);
  });
  for (const char* pattern : {"'src/*.rs' fits no file", "'*.{ts,tsx}' fits only", "'*.[ch]' fits only"}) {
    TEST_CHECK(warned.contains(pattern));
  }
  TEST_CHECK(warned.contains("warning: ") && warned.contains("browser.workbench_formatters"));
  TEST_CHECK(!warned.contains("*.py'") && std::ranges::count(warned, '\n') == 6); // three each time they are read
  TEST_CHECK(luciole::doubtsAbout(formatters).empty());
  TEST_CHECK(fits("[slug].ts", "[slug].ts") && !fits("*.{ts,tsx}", "a.ts") && !fits("*.[ch]", "a.c"));
  TEST_CHECK(!fits("src/*.rs", "a.rs") && !fits("**/*.rs", "a.rs"));

  write("[browser]\nworkbench_incant_editor = 'yes'\n");
  const auto issues = luciole::validateConfigFile(paths.base);
  TEST_CHECK(issues.size() == 1 && issues.front().key == "browser.workbench_incant_editor");

  // Its lines are wrapped in text and not in code, unless these say otherwise.
  const auto& workbench = service.settings().browser.workbench;
  write("");
  TEST_CHECK(service.reload() && workbench.wrapText && !workbench.wrapCode);
  write("[browser]\nworkbench_wrap_text = false\nworkbench_wrap_code = true\n");
  TEST_CHECK(service.reload() && !workbench.wrapText && workbench.wrapCode);

  write("");
  TEST_CHECK(service.reload());
  std::vector<luciole::OverrideEdit> edits;
  edits.emplace_back(P::WorkbenchIncantEditor, true);
  edits.emplace_back(P::WorkbenchCompleteWhileTyping, true);
  edits.emplace_back(P::WorkbenchFormatters, formatters);
  edits.emplace_back(P::WorkbenchWrapText, false);
  edits.emplace_back(P::WorkbenchWrapCode, true);
  TEST_CHECK(service.saveOverrides(edits) == luciole::AtomicWriteState::Durable);
  std::ifstream saved(paths.overrides);
  const std::string text((std::istreambuf_iterator<char>(saved)), {});
  TEST_CHECK(text.contains("workbench_incant_editor = true"));
  TEST_CHECK(text.contains("workbench_complete_while_typing = true"));
  TEST_CHECK(service.reload() && service.settings().browser.workbench.formatters == formatters);
  TEST_CHECK(text.contains("workbench_wrap_text = false") && text.contains("workbench_wrap_code = true"));
  return 0;
}
