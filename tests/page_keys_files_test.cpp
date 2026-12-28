#include "clipboard/text_clipboard.h"
#include "garden_rig.h"
#include "git_repository.h"
#include "ui/controls/diff_view.h"
#include "ui/controls/markdown_view.h"

#include <format>
#include <optional>
#include <string>
#include <vector>

// While a view of a file's text has the keyboard, no key that is meant for a text acts on a file.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  struct Chord {
    std::string_view name;
    std::uint32_t sym = 0;
    std::uint32_t modifiers = 0;
    std::uint32_t utf32 = 0;
  };

  constexpr auto kShift = KeyMod::Shift;
  const Chord kChords[]{
      {"Ctrl+V", 'v', kCtrl},
      {"Ctrl+X", 'x', kCtrl},
      {"Ctrl+C", 'c', kCtrl},
      {"Ctrl+Insert", XKB_KEY_Insert, kCtrl},
      {"Shift+Insert", XKB_KEY_Insert, kShift},
      {"Ctrl+Z", 'z', kCtrl},
      {"Ctrl+Shift+Z", 'Z', kCtrl | kShift},
      {"Delete", XKB_KEY_Delete},
      {"Shift+Delete", XKB_KEY_Delete, kShift},
      {"BackSpace", XKB_KEY_BackSpace},
      {"Shift+BackSpace", XKB_KEY_BackSpace, kShift},
      {"Return", XKB_KEY_Return},
      {"KP_Enter", XKB_KEY_KP_Enter},
      {"Shift+Return", XKB_KEY_Return, kShift},
      {"Ctrl+Return", XKB_KEY_Return, kCtrl},
      {"Ctrl+Shift+Return", XKB_KEY_Return, kCtrl | kShift},
      {"Ctrl+Alt+Return", XKB_KEY_Return, kCtrl | kAlt},
      {"Alt+Shift+Return", XKB_KEY_Return, kAlt | kShift},
      {"Alt+Down", XKB_KEY_Down, kAlt},
      {"F2", XKB_KEY_F2},
      {"Shift+F2", XKB_KEY_F2, kShift},
      {"Space", XKB_KEY_space, 0, ' '},
      {"Shift+Space", XKB_KEY_space, kShift, ' '},
      {"Ctrl+Space", XKB_KEY_space, kCtrl},
      {"x", 'x', 0, 'x'},
      {"Shift+X", 'X', kShift, 'X'},
      {"Ctrl+Alt+C", 'c', kCtrl | kAlt},
      {"Ctrl+Alt+U", 'u', kCtrl | kAlt},
      {"Ctrl+Shift+N", 'N', kCtrl | kShift},
      {"Ctrl+Alt+N", 'n', kCtrl | kAlt},
      {"Ctrl+Shift+I", 'I', kCtrl | kShift},
      {"Ctrl+S", 's', kCtrl},
  };

  // What the files, the clipboard and the selection are.
  std::string state(Rig& rig) {
    std::string out;
    for (const auto& name : static_cast<const Garden&>(rig.files).names()) {
      out += name + " ";
    }
    out += std::format("| trashed {} | opened {} | clipboard", rig.files.trashed(), fs::exists(rig.files.opened()));
    if (!rig.clipboard->hasFiles()) {
      out += std::format(" text '{}'", rig.clipboard->clipboardText().value_or(""));
    } else {
      rig.clipboard->requestFiles([&](std::optional<ClipboardFiles> files) {
        for (const auto& location : files->payload.locations) {
          out += std::format(" {}{}", location.uri(), files->payload.cut ? " (cut)" : "");
        }
      });
    }
    out += std::format(" | at {} in {} |", rig.cursorAt(), rig.folder());
    for (const auto id : rig.model().selectedIds()) {
      out += " " + rig.model().entry(id)->name;
    }
    out += std::format(" | window {}", static_cast<int>(rig.context().activePopup().kind()));
    return out;
  }

  // A file is copied in the list, and then `opens` shows a view of another one, which has the keyboard.
  void changesNothing(void (*prepare)(const Garden&), void (*opens)(Rig&), bool (*viewFocused)(Rig&)) {
    std::optional<Garden> files;
    std::optional<Rig> rig;
    int acted = 0;
    for (const auto& chord : kChords) {
      if (!rig) {
        files.emplace();
        files->seat = true;
        prepare(*files);
        rig.emplace(*files);
        rig->choose("plant.rs");
        rig->key('c', kCtrl);
        rig->frames();
        TEST_CHECK(rig->clipboard->hasFiles());
        opens(*rig);
        rig->frames();
        TEST_CHECK(viewFocused(*rig));
      }
      const auto before = state(*rig);
      rig->key(chord.sym, chord.modifiers, chord.utf32);
      rig->frames(150ms);
      const auto after = state(*rig);
      if (after != before || !viewFocused(*rig)) {
        std::println("{}: '{}' became '{}', view focused {}", chord.name, before, after, viewFocused(*rig));
        ++acted;
        rig.reset();
        files.reset();
      }
    }
    TEST_CHECK(acted == 0);
  }

  DiffView* diffView(Rig& rig) { return dynamic_cast<DiffView*>(rig.slot()->content()); }

  void inTheChanges(const LateEngine& /*engine*/) {
    if (!haveGit()) {
      return;
    }
    static std::optional<Repository> repository;
    changesNothing(
        [](const Garden& files) {
          repository.emplace(files.folder);
          files.write("long.txt", "one\n");
          repository->commit();
          files.write("long.txt", "two\n");
        },
        [](Rig& rig) {
          rig.choose("long.txt");
          rig.until([&] { return rig.shownName() == "long.txt" && rig.slot()->changes().available; });
          rig.frames();
          rig.click(rig.slot()->showChangesButton());
          rig.until([&] { return diffView(rig) != nullptr && diffView(rig)->settled(); });
        },
        [](Rig& rig) {
          return diffView(rig) != nullptr && rig.context().dispatcher().focusedArea() == &diffView(rig)->inputArea();
        }
    );
  }

  MarkdownView* formattedView(Rig& rig) { return AppRig::find<MarkdownView>(rig.slot()); }

  void inTheFormattedView(const LateEngine& /*engine*/) {
    changesNothing(
        [](const Garden& files) { files.write("notes.md", "Paragraph\n"); },
        [](Rig& rig) {
          rig.choose("notes.md");
          rig.until([&] { return rig.shownName() == "notes.md" && rig.bar().enableAvailable; });
          rig.frames();
          rig.click(rig.slot()->enableEditingButton());
          const auto text = [&] { return AppRig::find<EngineEditorView>(rig.slot()); };
          rig.until([&] { return text() != nullptr && text()->settled() && rig.page().editorFocused(); });
          rig.frames();
          rig.click(rig.slot()->formattedButton());
          rig.until([&] { return formattedView(rig) != nullptr && formattedView(rig)->settled(); });
        },
        [](Rig& rig) {
          return formattedView(rig) != nullptr
              && rig.context().dispatcher().focusedArea() == &formattedView(rig)->inputArea();
        }
    );
  }
} // namespace

int main(int argc, char** argv) {
  luciole::test::isolateGit();
  return runCases(argc, argv, {{"changes", inTheChanges}, {"formatted", inTheFormattedView}});
}
