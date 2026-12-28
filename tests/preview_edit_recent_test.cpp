#include "i18n/i18n.h"
#include "preview_edit_rig.h"
#include "ui/controls/engine_editor_view.h"

// A file edited from the list of recent files, which does not look at its files again: the editor hears of a change by
// another program all the same, as for a file edited from its folder.
namespace {
  using namespace luciole;
  using namespace luciole::test::edit;

  // The list of recent files with a.txt, as its provider lists one, and which stays as it is.
  void listRecent(Rig& rig, const fs::path& path) {
    struct stat info{};
    TEST_CHECK(::stat(path.c_str(), &info) == 0);
    DirectoryEntry entry{
        .id = 100,
        .place = Location::fromUri("recent:///r1"),
        .name = "r1",
        .type = FileType::Regular,
        .size = static_cast<std::uint64_t>(info.st_size),
        .modifiedSeconds = static_cast<std::uint64_t>(info.st_mtim.tv_sec),
        .contentType = "text/plain",
    };
    entry.setShortcutTarget(Location::fromPath(path.native()));
    rig.browser.stop();
    DirectorySnapshot data{
        .generation = rig.browser.model().snapshot().generation + 1,
        .location = Location::recent(),
        .status = DirectoryStatus::Ready,
        .entries = {},
        .error = {},
        .monitorError = {}
    };
    data.entries = std::vector{entry};
    rig.browser.model().applySnapshot(std::move(data));
  }

  void editFromRecent(Rig& rig, const fs::path& path, bool engine) {
    rig.editor->setUsesEngine(engine);
    listRecent(rig, path);
    TEST_CHECK(rig.browser.model().select(100));
    rig.frame();
    rig.skew += WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.bar().enableAvailable);
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] {
      const auto* view = dynamic_cast<EngineEditorView*>(rig.slot().content());
      const bool shown = engine ? view != nullptr && view->settled() : rig.codeEditor() != nullptr;
      return shown && rig.editor->textFocused();
    });
  }

  // All of the text, as a copy of it has it.
  std::string held(Rig& rig) {
    rig.clipboard.text.reset();
    TEST_CHECK(rig.key('a', KeyMod::Ctrl) && rig.key('c', KeyMod::Ctrl));
    rig.frames([&] { return rig.clipboard.text.has_value(); });
    TEST_CHECK(rig.key(XKB_KEY_Home, KeyMod::Ctrl));
    return rig.clipboard.text.value_or("");
  }

  // Writes it as most programs do, to another file that takes its place.
  void replace(const Files& files, std::string_view bytes) {
    fs::rename(files.write("a.new", bytes), files.folder / "a.txt");
  }

  // Frames until the editor's text is this, which an outside change reaches after its file was read.
  void awaitText(Rig& rig, std::string_view text) {
    rig.frames([&] { return held(rig) == text; });
    TEST_CHECK(!rig.editor->unsaved() && rig.bar().notice.empty());
  }

  // Stop Editing, without a save. After it no outside change is heard of: the watch ended with the edit.
  void endsWithTheEdit(Rig& rig, const Files& files) {
    rig.click(rig.slot().stopEditingButton());
    if (rig.editor->gate().asking()) {
      rig.frames([&] { return rig.question.has_value(); });
      rig.chooseNo();
    }
    rig.frames([&] { return !rig.editor->gate().editing(); });
    rig.idle();
    const int listed = rig.refreshes;
    replace(files, "later\n");
    rig.idle();
    TEST_CHECK(rig.refreshes == listed);
  }

  // The Incant editor: a text without edits takes over what is there, one with edits says so.
  void takesOver(::test::SceneCapture& capture) {
    const Files files;
    const auto path = files.write("a.txt", "one\n");
    Rig rig(files, capture, files.folder);
    editFromRecent(rig, path, true);

    files.write("a.txt", "written in place\n");
    rig.frames([&] { return rig.refreshes > 0; }); // the list is listed anew, which tells the new size
    awaitText(rig, "written in place\n");
    replace(files, "replaced\n");
    awaitText(rig, "replaced\n");

    // A save of the editor's own is no change by another program.
    rig.type("1");
    rig.saveKeys();
    rig.idle();
    TEST_CHECK(files.read("a.txt") == "1replaced\n" && rig.bar().notice.empty() && !rig.editor->unsaved());

    rig.type("2");
    replace(files, "theirs\n");
    rig.frames([&] { return rig.bar().notice.contains("changed on disk"); });
    TEST_CHECK(rig.editor->unsaved() && held(rig).contains("replaced"));
    TEST_CHECK(files.read("a.txt") == "theirs\n");
    endsWithTheEdit(rig, files);
  }

  // The original editor takes no change over, from a folder neither: it says so, and writes nothing over the file.
  void tellsOfTheChange(::test::SceneCapture& capture) {
    const Files files;
    const auto path = files.write("a.txt", "one\n");
    Rig rig(files, capture, files.folder);
    editFromRecent(rig, path, false);

    // A save of the editor's own is no change by another program.
    rig.type("1");
    rig.saveKeys();
    rig.idle();
    TEST_CHECK(files.read("a.txt") == "1one\n" && rig.bar().notice.empty() && !rig.editor->unsaved());

    const int listed = rig.refreshes;
    files.write("a.txt", "theirs\n");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.save.changed-while-edited"); });
    TEST_CHECK(rig.refreshes > listed && !rig.editor->unsaved()); // listed anew, which tells the new size
    rig.type("2");
    rig.saveKeys();
    TEST_CHECK(rig.editor->unsaved() && files.read("a.txt") == "theirs\n");
    endsWithTheEdit(rig, files);
  }
} // namespace

int main(int argc, char** argv) {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  // Both editors, or the one that the command line names.
  if (argc < 2 || std::string_view(argv[1]) == "built-in") {
    tellsOfTheChange(*capture);
  }
  if (argc < 2 || std::string_view(argv[1]) == "engine") {
    takesOver(*capture);
  }
  std::println("preview-edit-recent: all checks passed");
  return 0;
}
