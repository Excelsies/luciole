#include "config/settings.h"
#include "temp_folder.h"
#include "test_check.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// The preference for how changes are shown: inline unless told otherwise, checked like every other value, and saved.
int main() {
  using P = luciole::BrowserPreference;
  using luciole::WorkbenchDiffView;
  const luciole::test::TempFolder folder("luciole-diff-preferences");
  const luciole::ConfigPaths paths{
      .base = folder.path() / "config.toml",
      .overrides = folder.path() / "settings.toml",
  };
  const auto write = [&](const char* text) { TEST_CHECK((std::ofstream(paths.base) << text).good()); };

  write("");
  luciole::ConfigService service(paths);
  TEST_CHECK(service.reload() && service.settings().browser.workbench.diffView == WorkbenchDiffView::Inline);
  write("[browser]\nworkbench_diff_view = 'side-by-side'\n");
  TEST_CHECK(service.reload() && service.settings().browser.workbench.diffView == WorkbenchDiffView::SideBySide);

  write("[browser]\nworkbench_diff_view = 'above'\n");
  const auto issues = luciole::validateConfigFile(paths.base);
  TEST_CHECK(issues.size() == 1 && issues.front().key == "browser.workbench_diff_view");

  write("");
  TEST_CHECK(service.reload());
  std::vector<luciole::OverrideEdit> edits;
  edits.emplace_back(P::WorkbenchDiffView, WorkbenchDiffView::SideBySide);
  TEST_CHECK(service.saveOverrides(edits) == luciole::AtomicWriteState::Durable);
  std::ifstream saved(paths.overrides);
  const std::string text((std::istreambuf_iterator<char>(saved)), {});
  TEST_CHECK(text.contains("workbench_diff_view = \"side-by-side\"") || text.contains("'side-by-side'"));
  return 0;
}
