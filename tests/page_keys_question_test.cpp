#include "garden_rig.h"
#include "ui/controls/code_editor_view.h"

#include <chrono>
#include <print>
#include <string>
#include <string_view>

// The question "Save Changes to <name>?" closed without a choice, by Escape and by its close button: the editor stays
// with its text, its caret and the keyboard, the list marks its file, and what was asked for does not happen.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  struct Way {
    std::string_view name;
    void (*go)(Rig& rig);
  };
  const Way kWays[]{
      {"another file", [](Rig& rig) { rig.choose("tools.txt"); }},
      {"stop editing", [](Rig& rig) { rig.click(rig.slot()->stopEditingButton()); }},
      {"another folder", [](Rig& rig) { rig.key(XKB_KEY_Up, kAlt); }},
      {"another view", [](Rig& rig) { rig.key('1', kCtrl); }},
  };

  void closeButton(Rig& rig) {
    rig.frames(); // which put the buttons where they are
    auto* const button = AppRig::find<Button>(rig.context().activePopup().scene(), [](const Button& each) {
      return each.label() == nullptr || each.label()->text().empty();
    });
    TEST_CHECK(button != nullptr);
    rig.click(*button, true);
  }

  bool edits(const Rig& rig, bool incant) {
    if (incant) {
      return rig.edits("bed.rs");
    }
    auto* const editor = AppRig::find<CodeEditorView>(rig.slot());
    return editor != nullptr && editor->settled() && rig.shownName() == "bed.rs" && rig.page().editorFocused();
  }

  void stays(const LateEngine& /*engine*/) {
    for (const bool incant : {true, false}) {
      for (const bool escape : {true, false}) {
        for (const auto& way : kWays) {
          std::println("{}, {}, {}", incant ? "incant" : "built-in", escape ? "Escape" : "close button", way.name);
          const Garden files;
          if (!incant) {
            files.set("workbench_incant_editor = true", "workbench_incant_editor = false");
          }
          Rig rig(files);
          rig.choose("bed.rs");
          rig.until([&] { return rig.shownName() == "bed.rs" && rig.bar().enableAvailable; });
          rig.frames();
          rig.click(rig.slot()->enableEditingButton());
          rig.until([&] { return edits(rig, incant); });
          rig.type("x");
          rig.until([&] { return rig.bar().unsaved && edits(rig, incant); });
          const auto leave = [&] {
            way.go(rig);
            rig.until([&] { return rig.asks(); });
          };
          leave();
          if (escape) {
            rig.key(XKB_KEY_Escape);
          } else {
            closeButton(rig);
          }
          rig.until([&] { return !rig.page().popup(); });
          rig.frames(100ms);
          rig.until([&] { return edits(rig, incant) && rig.folder() == "/garden" && rig.cursorAt() == "bed.rs"; });
          rig.frames(500ms);
          TEST_CHECK(!rig.asks() && edits(rig, incant) && rig.bar().unsaved);
          TEST_CHECK(files.read("bed.rs") == kBed && files.untouched());
          // The caret is where it was, and a later leave asks afresh.
          rig.type("y");
          rig.frames(200ms);
          leave();
          rig.answer("Save");
          rig.until([&] { return !rig.page().popup() && files.read("bed.rs") == "xywater();\n"; });
        }
      }
    }
  }
} // namespace

int main(int argc, char** argv) { return runCases(argc, argv, {{"stays", stays}}); }
