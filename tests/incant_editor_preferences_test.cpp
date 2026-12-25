#include "config/settings.h"
#include "temp_folder.h"
#include "test_check.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// The preferences for the Incant editor: off unless turned on, checked like every other value, and saved.
int main() {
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

  write("[browser]\nworkbench_incant_editor = 'yes'\n");
  const auto issues = luciole::validateConfigFile(paths.base);
  TEST_CHECK(issues.size() == 1 && issues.front().key == "browser.workbench_incant_editor");

  write("");
  TEST_CHECK(service.reload());
  std::vector<luciole::OverrideEdit> edits;
  edits.emplace_back(P::WorkbenchIncantEditor, true);
  edits.emplace_back(P::WorkbenchCompleteWhileTyping, true);
  edits.emplace_back(P::WorkbenchFormatters, formatters);
  TEST_CHECK(service.saveOverrides(edits) == luciole::AtomicWriteState::Durable);
  std::ifstream saved(paths.overrides);
  const std::string text((std::istreambuf_iterator<char>(saved)), {});
  TEST_CHECK(text.contains("workbench_incant_editor = true"));
  TEST_CHECK(text.contains("workbench_complete_while_typing = true"));
  TEST_CHECK(service.reload() && service.settings().browser.workbench.formatters == formatters);
  return 0;
}
