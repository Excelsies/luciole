#include "garden_rig.h"
#include "i18n/i18n.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/select.h"

#include <array>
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

  // Another default view chosen in Settings takes the editor's view away. Staying brings Workbench back with the file
  // and the editor, and leaves the choice as made.
  void staysAfterAnotherDefaultView(const LateEngine& /*engine*/) {
    // Grid, List and Columns, as the list of the setting has them.
    for (const std::size_t other : {0U, 1U, 2U}) {
      for (const bool escape : {true, false}) {
        std::println("default view {} in Settings, {}", other, escape ? "Escape" : "close button");
        const Garden files;
        Rig rig(files);
        rig.edit("bed.rs");
        rig.type("x");
        rig.until([&] { return rig.bar().unsaved && rig.edits("bed.rs"); });
        rig.key(XKB_KEY_comma, kCtrl);
        rig.until([&] { return rig.context().activePopup().kind() == ActivePopup::Kind::Settings; });
        // The search field takes what is typed, and leaves the rows of the setting it names.
        rig.type(i18n::tr("settings.view-mode.label"));
        rig.frames(200ms);
        auto* const choice = AppRig::find<Select>(rig.context().activePopup().scene());
        TEST_CHECK(choice != nullptr && choice->selectedIndex() == 3);
        choice->setSelectedIndex(other); // as picked from its list
        const auto chosen = std::array{ViewMode::Grid, ViewMode::List, ViewMode::Miller}.at(other);
        rig.until([&] { return rig.context().viewMode() == chosen; });
        rig.frames(200ms);
        rig.key(XKB_KEY_Escape);
        rig.until([&] { return rig.asks(); });
        if (escape) {
          rig.key(XKB_KEY_Escape);
        } else {
          closeButton(rig);
        }
        rig.until([&] { return !rig.page().popup(); });
        rig.until([&] { return rig.context().viewMode() == ViewMode::Workbench && rig.edits("bed.rs"); });
        rig.frames(500ms);
        TEST_CHECK(!rig.asks() && rig.edits("bed.rs") && rig.bar().unsaved && rig.cursorAt() == "bed.rs");
        TEST_CHECK(rig.context().settings().viewMode == chosen);
        TEST_CHECK(files.read("bed.rs") == kBed && files.untouched());
        rig.type("y");
        rig.key('s', kCtrl);
        rig.until([&] { return files.read("bed.rs") == "xywater();\n"; });
      }
    }
  }

  // Chooses List as the default view in Settings, and closes them.
  void chooseListView(Rig& rig) {
    rig.key(XKB_KEY_comma, kCtrl);
    rig.until([&] { return rig.context().activePopup().kind() == ActivePopup::Kind::Settings; });
    rig.type(i18n::tr("settings.view-mode.label"));
    rig.frames(200ms);
    auto* const choice = AppRig::find<Select>(rig.context().activePopup().scene());
    TEST_CHECK(choice != nullptr && choice->selectedIndex() == 3);
    choice->setSelectedIndex(1); // as picked from its list
    rig.until([&] { return rig.context().viewMode() == ViewMode::List; });
    rig.frames(200ms);
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return rig.asks(); });
  }

  // With a view remembered per folder, going back to the folder of a file that the list does not have is a visit,
  // whose view would replace Workbench and the editor with it.
  void staysAfterAVisitWithFolderViews(const LateEngine& /*engine*/) {
    const Garden files;
    files.set("record_visits = false", "record_visits = false\nremember_folder_views = true");
    Rig rig(files);
    rig.editAhead();
    rig.type("x");
    rig.until([&] { return rig.bar().unsaved && rig.edits("spade.txt"); });
    chooseListView(rig);
    rig.key(XKB_KEY_Escape);
    rig.until([&] { return !rig.page().popup(); });
    rig.frames(1000ms);
    TEST_CHECK(!rig.asks() && rig.context().viewMode() == ViewMode::Workbench);
    TEST_CHECK(rig.edits("spade.txt") && rig.bar().unsaved && rig.context().settings().viewMode == ViewMode::List);
    TEST_CHECK(files.read("shed/spade.txt") == "one\n" && files.untouched());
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

int main(int argc, char** argv) {
  return runCases(
      argc, argv,
      {{"stays", stays},
       {"default-view", staysAfterAnotherDefaultView},
       {"folder-view", staysAfterAVisitWithFolderViews}}
  );
}
