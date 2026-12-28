#pragma once

#include "app_rig.h"
#include "incant/engine_path.h"
#include "late_engine.h"
#include "ui/controls/context_menu.h"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// The application with a few small files of code, and what a user does with them.
namespace luciole::test {
  using namespace std::chrono_literals;

  constexpr auto kCtrl = KeyMod::Ctrl;
  constexpr auto kAlt = KeyMod::Alt;
  constexpr std::string_view kBed = "water();\n";
  constexpr std::string_view kPlant = "// here\npub fn water() {}\n";
  // Broken into many rows where long lines are wrapped.
  inline const std::string kLongBed = [] {
    std::string line = "water(";
    for (int i = 0; i < 60; ++i) {
      line += std::format("bucket{}, ", i);
    }
    return line + "1);\n";
  }();
  // Whether the suite runs with long lines wrapped.
  inline bool wrapsAll() { return std::getenv("LUCIOLE_TEST_WRAPPED") != nullptr; }
  inline const std::string kGivenUp = "The editor was busy, so what was typed last was dropped.";

  // Two files, of which the first names what the second declares, and a third one.
  struct Garden : AppFiles {
    std::vector<std::string> before;
    explicit Garden(bool sidebar = false) {
      if (sidebar) {
        set("show_sidebar = false", "show_sidebar = true");
      }
      if (wrapsAll()) {
        set("workbench_incant_editor = true", "workbench_incant_editor = true\nworkbench_wrap_code = true");
      }
      write("bed.rs", kBed);
      write("plant.rs", kPlant);
      write("tools.txt", "rake\n");
      fs::create_directories(folder / "shed");
      write("shed/spade.txt", "one\n");
      before = names();
    }
    // Nothing was thrown away, renamed, made or opened.
    bool untouched() const { return names() == before && trashed() == 0 && !fs::exists(opened()); }
  };

  // Stops the engines this process started, as the system does when it is out of memory.
  inline void killEngines() {
    for (const auto& thread : fs::directory_iterator("/proc/self/task")) {
      std::ifstream children(thread.path() / "children");
      for (pid_t child = 0; children >> child;) {
        std::string name;
        std::getline(std::ifstream(std::format("/proc/{}/comm", child)), name);
        if (name == "late-engine") {
          (void)::kill(child, SIGKILL);
        }
      }
    }
  }

  struct Rig : AppRig {
    using AppRig::AppRig;

    void remove(int times = 1) const {
      for (int i = 0; i < times; ++i) {
        key(XKB_KEY_Delete);
      }
    }
    void back() const { key(XKB_KEY_minus, kCtrl | kAlt); }
    // The file as the editor has it, by a save.
    std::string saved(std::string_view name, std::source_location caller = std::source_location::current()) {
      until([&] { return edits(name); }, caller);
      frames();
      until([&] { return edits(name); }, caller);
      key('s', kCtrl);
      frames();
      until([&] { return !bar().unsaved; }, caller);
      return static_cast<const Garden&>(files).read(name);
    }
    // Keys and texts that do something in the list.
    void pressAll() const {
      remove(2);
      key(XKB_KEY_F2);
      key(XKB_KEY_Return);
      type("x");
      compose("y");
      key('f', kCtrl);
      key('a', kCtrl);
      key(XKB_KEY_BackSpace);
      key(XKB_KEY_Down);
    }
    bool cursorShown() const { return context().millerView().keyboardFocus(); }
    std::string cursorAt() const {
      const auto at = model().selection().focused;
      return at ? model().entry(*at)->name : std::string();
    }
    std::string folder() const { return model().snapshot().location->nativePath()->substr(files.home.native().size()); }
    // Presses the command of the editor's menu that wraps long lines, or no longer does. False when there is none.
    bool pressWrap() {
      auto* const scene = context().activePopup().scene();
      auto* const menu = AppRig::find<ContextMenuControl>(scene);
      const auto* const line =
          AppRig::find<Label>(scene, [](const Label& each) { return each.text() == "Wrap Long Lines"; });
      if (menu == nullptr || line == nullptr) {
        return false;
      }
      // It may be further down than the menu shows.
      const auto at = sceneRect(*line);
      const float y = at.y + (at.height / 2) - sceneRect(*menu).y;
      for (std::size_t i = 0; i < menu->entryCount(); ++i) {
        if (y >= menu->rowTop(i) && y < menu->rowBottom(i)) {
          menu->setHighlightedIndex(i);
          key(XKB_KEY_Return);
          return true;
        }
      }
      return false;
    }
    // Rests the pointer on shed/spade.txt where the column ahead of the list shows it, and edits it from there: the
    // list itself does not have the file.
    void editAhead(std::source_location caller = std::source_location::current()) {
      choose("shed", caller);
      frames(300ms);
      const auto at = [&] {
        return AppRig::find<Label>(page().root(), [](const Label& each) { return each.text() == "spade.txt"; });
      };
      until([&] { return at() != nullptr; }, caller);
      const auto name = sceneRect(*at());
      PointerEvent event{
          .type = PointerEvent::Type::Enter,
          .serial = 1000,
          .surface = page().boundSurface()->wlSurface(),
          .sx = name.x + 4,
          .sy = name.y + (name.height / 2)
      };
      app->pointer(event);
      event.type = PointerEvent::Type::Motion;
      event.sx += 2;
      app->pointer(event);
      until([&] { return shownName() == "spade.txt" && bar().enableAvailable; }, caller);
      frames();
      click(slot()->enableEditingButton());
      until([&] { return edits("spade.txt"); }, caller);
    }
    // The open menu's row with this label, reached with the arrow keys.
    bool highlight(std::string_view label) {
      auto* const scene = context().activePopup().scene();
      auto* const menu = AppRig::find<ContextMenuControl>(scene);
      const auto* const line = AppRig::find<Label>(scene, [&](const Label& each) { return each.text() == label; });
      if (menu == nullptr || line == nullptr) {
        return false;
      }
      const auto at = sceneRect(*line);
      const float y = at.y + (at.height / 2) - sceneRect(*menu).y;
      for (std::size_t press = 0; press < menu->entryCount(); ++press) {
        key(XKB_KEY_Down);
        const auto row = menu->highlightedIndex();
        if (row < menu->entryCount() && y >= menu->rowTop(row) && y < menu->rowBottom(row)) {
          return true;
        }
      }
      return false;
    }
    // From the first file to the second one, by the name at its start.
    void jump(std::source_location caller = std::source_location::current()) {
      edit("bed.rs", caller);
      key(XKB_KEY_F12);
      until([&] { return edits("plant.rs"); }, caller);
      frames();
    }
  };

  // Nobody has the keys: a file was to be edited, and then it was not.
  struct Nobodys : Rig {
    explicit Nobodys(const Garden& files) : Rig(files) { again(); }
    void again() {
      choose("tools.txt");
      until([&] { return shownName() == "tools.txt" && bar().enableAvailable; });
      frames();
      click(slot()->enableEditingButton());
      key(XKB_KEY_Escape);
      until([&] { return bar().enableAvailable && !page().popup(); });
      frames(200ms);
      TEST_CHECK(bar().enableAvailable && !page().hasKeys() && !page().editorFocused());
    }
  };

  inline void
  same(std::string_view is, std::string_view wants, std::source_location caller = std::source_location::current()) {
    if (is != wants) {
      std::println("line {}: '{}', and not '{}'", caller.line(), is, wants);
      TEST_CHECK(false);
    }
  }

  // A press on a drive: the folder comes once that is mounted, if it ever is.
  inline void pressDrive(Rig& rig) {
    rig.context().opensFolder();
    rig.context().dispatcher().setFocus(rig.list()->focusArea());
    rig.frames();
    TEST_CHECK(!rig.page().hasKeys() && !rig.page().editorFocused());
  }

  // Runs all cases, or the one that the command line names.
  using Case = std::pair<std::string_view, void (*)(const LateEngine&)>;
  inline int runCases(int argc, char** argv, std::initializer_list<Case> cases) {
    if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
      std::println("skipped, as there is no text engine");
      return 77;
    }
    const LateEngine engine;
    bool ran = false;
    for (const auto& [name, test] : cases) {
      if (argc < 2 || name == argv[1]) {
        std::println("{}", name);
        test(engine);
        ran = true;
      }
    }
    return ran ? 0 : 1;
  }
} // namespace luciole::test
