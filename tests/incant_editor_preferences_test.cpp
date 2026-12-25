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

  write("[browser]\nworkbench_incant_editor = 'yes'\n");
  const auto issues = luciole::validateConfigFile(paths.base);
  TEST_CHECK(issues.size() == 1 && issues.front().key == "browser.workbench_incant_editor");

  write("");
  TEST_CHECK(service.reload());
  std::vector<luciole::OverrideEdit> edits;
  edits.emplace_back(P::WorkbenchIncantEditor, true);
  edits.emplace_back(P::WorkbenchCompleteWhileTyping, true);
  TEST_CHECK(service.saveOverrides(edits) == luciole::AtomicWriteState::Durable);
  std::ifstream saved(paths.overrides);
  const std::string text((std::istreambuf_iterator<char>(saved)), {});
  TEST_CHECK(text.contains("workbench_incant_editor = true"));
  TEST_CHECK(text.contains("workbench_complete_while_typing = true"));
  return 0;
}
