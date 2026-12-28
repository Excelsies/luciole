#include "audio_visual_clips.h"
#include "config/settings.h"
#include "scene_capture.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/controls/label.h"
#include "ui/controls/toggle.h"
#include "ui/dialogs/settings_dialog.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <print>
#include <string>
#include <string_view>

// The Incant Editor row of the settings dialog, with and without the engine.
namespace {
  namespace fs = std::filesystem;

  constexpr std::string_view kMissing = "The Incant engine was not found, so Luciole's own editor is used.";
  constexpr std::string_view kHint = "Text files are edited in Incant. The engine runs only while a file is edited, "
                                     "with about 2 to 4 MB of memory for a normal file; off, Luciole's "
                                     "own editor opens";

  template <class T, class Match> T* find(Node& node, const Match& match) {
    if (auto* typed = dynamic_cast<T*>(&node); typed != nullptr && match(*typed)) {
      return typed;
    }
    for (const auto& child : node.children()) {
      if (auto* found = find<T>(*child, match)) {
        return found;
      }
    }
    return nullptr;
  }

  Label* labelWithText(Node& root, std::string_view text) {
    return find<Label>(root, [text](Label& label) { return label.text() == text; });
  }

  Toggle* editorToggle(Node& root) {
    Label* title = labelWithText(root, "Incant Editor");
    TEST_CHECK(title != nullptr);
    for (Node* row = title->parent(); row != nullptr; row = row->parent()) {
      if (auto* toggle = find<Toggle>(*row, [](Toggle&) { return true; })) {
        return toggle;
      }
    }
    return nullptr;
  }

  std::unique_ptr<SettingsDialog> openSettings() {
    return std::make_unique<SettingsDialog>([](luciole::OverrideEdit) {}, [] {}, [] {}, [] {}, [] {}, false);
  }

  // What the row says and shows, with the switch off and on.
  void shows(std::string_view said, std::string_view unsaid) {
    const auto dialog = openSettings();
    luciole::BrowserSettings settings;
    for (const bool on : {false, true}) {
      settings.workbench.incantEditor = on;
      dialog->sync(settings, luciole::BrowserSettings{}, false, "");
      TEST_CHECK(labelWithText(*dialog, said) != nullptr);
      TEST_CHECK(labelWithText(*dialog, unsaid) == nullptr);
      const auto* toggle = editorToggle(*dialog);
      TEST_CHECK(toggle != nullptr && toggle->checked() == on && toggle->enabled());
    }
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  test::audio::useDarkTheme();
  const luciole::test::TempFolder folder("luciole-incant-settings");
  const auto engine = folder.path() / "incant-engine";
  const auto started = folder.path() / "started";

  TEST_CHECK(::setenv("INCANT_ENGINE", engine.c_str(), 1) == 0);
  shows(kMissing, kHint);

  std::ofstream(engine) << "#!/bin/sh\n: > '" << started.native() << "'\n";
  fs::permissions(engine, fs::perms::owner_all);
  shows(kHint, kMissing);
  TEST_CHECK(!fs::exists(started)); // looked for, never started

  std::println("incant-settings: all checks passed");
  return 0;
}
