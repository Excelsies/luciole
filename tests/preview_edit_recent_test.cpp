#include "i18n/i18n.h"
#include "incant/engine_path.h"
#include "preview_edit_rig.h"
#include "ui/controls/engine_editor_view.h"

// A file edited from a list that does not look at its files again, as the recent files and the results of a recursive
// search: the editor hears of a change by another program all the same, as for a file edited from its folder.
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

  enum class List { Recent, Search };

  // The results of a recursive search for the file, which is in a folder below the one searched.
  void listSearch(Rig& rig, const fs::path& path) {
    rig.browser.setSearchRecursive(true);
    rig.browser.setSearchQuery(path.filename().string());
    rig.frames([&] {
      return rig.browser.model().snapshot().status == DirectoryStatus::Ready
          && rig.row(path.filename().string()).has_value();
    });
  }

  void editFrom(Rig& rig, List list, const fs::path& path, bool engine) {
    rig.editor->setUsesEngine(engine);
    if (list == List::Recent) {
      listRecent(rig, path);
      TEST_CHECK(rig.browser.model().select(100));
    } else {
      listSearch(rig, path);
      rig.select(path.filename().string());
    }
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

  // The file's name below the private folder.
  std::string_view nameOf(List list) { return list == List::Recent ? "a.txt" : "sub/a.txt"; }

  // Writes it as most programs do, to another file that takes its place.
  void replace(const fs::path& path, std::string_view bytes) {
    const auto beside = path.parent_path() / "a.new";
    TEST_CHECK((std::ofstream(beside, std::ios::binary) << bytes).good());
    fs::rename(beside, path);
  }

  // Frames until the editor's text is this, which an outside change reaches after its file was read.
  void awaitText(Rig& rig, std::string_view text) {
    rig.frames([&] { return held(rig) == text; });
    TEST_CHECK(!rig.editor->unsaved() && rig.bar().notice.empty());
  }

  // Stop Editing, without a save. After it no outside change is heard of: the watch ended with the edit.
  void endsWithTheEdit(Rig& rig, const fs::path& path) {
    rig.click(rig.slot().stopEditingButton());
    if (rig.editor->gate().asking()) {
      rig.frames([&] { return rig.question.has_value(); });
      rig.chooseNo();
    }
    rig.frames([&] { return !rig.editor->gate().editing(); });
    rig.idle();
    // A watch that goes on asks for a frame when the file changes.
    const int listed = rig.refreshes;
    const int asked = rig.frameRequests;
    replace(path, "later\n");
    const auto until = Clock::now() + std::chrono::milliseconds(300);
    while (Clock::now() < until) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(rig.refreshes == listed && rig.frameRequests == asked);
  }

  // The Incant editor: a text without edits takes over what is there, one with edits says so.
  void takesOver(::test::SceneCapture& capture, List list) {
    const Files files;
    const std::string name(nameOf(list));
    const auto path = files.write(name, "one\n");
    Rig rig(files, capture, files.folder);
    editFrom(rig, list, path, true);

    files.write(name, "written in place\n");
    if (list == List::Recent) {
      rig.frames([&] { return rig.refreshes > 0; }); // the list is listed anew, which tells the new size
    }
    awaitText(rig, "written in place\n");
    replace(path, "replaced\n");
    awaitText(rig, "replaced\n");

    // A save of the editor's own is no change by another program.
    rig.type("1");
    rig.saveKeys();
    rig.idle();
    TEST_CHECK(files.read(name) == "1replaced\n" && rig.bar().notice.empty() && !rig.editor->unsaved());

    rig.type("2");
    replace(path, "theirs\n");
    rig.frames([&] { return rig.bar().notice.contains("changed on disk"); });
    TEST_CHECK(rig.editor->unsaved() && held(rig).contains("replaced"));
    TEST_CHECK(files.read(name) == "theirs\n");
    endsWithTheEdit(rig, path);
  }

  // The original editor takes no change over, from a folder neither: it says so, and writes nothing over the file.
  void tellsOfTheChange(::test::SceneCapture& capture, List list) {
    const Files files;
    const std::string name(nameOf(list));
    const auto path = files.write(name, "one\n");
    Rig rig(files, capture, files.folder);
    editFrom(rig, list, path, false);

    // A save of the editor's own is no change by another program.
    rig.type("1");
    rig.saveKeys();
    rig.idle();
    TEST_CHECK(files.read(name) == "1one\n" && rig.bar().notice.empty() && !rig.editor->unsaved());

    const int listed = rig.refreshes;
    files.write(name, "theirs\n");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.save.changed-while-edited"); });
    // The recent files are listed anew, which tells the new size; search results only when the search runs again.
    TEST_CHECK((list == List::Search || rig.refreshes > listed) && !rig.editor->unsaved());
    rig.type("2");
    rig.saveKeys();
    TEST_CHECK(rig.editor->unsaved() && files.read(name) == "theirs\n");
    endsWithTheEdit(rig, path);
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
  // Both editors and both lists, or the ones that the command line names. Without a text engine only the built-in
  // editor's cases run, and the test counts as skipped.
  const std::string_view editors = argc > 1 ? argv[1] : "";
  const auto engine = incant::findEngine(incant::EnginePlaces::fromProcess());
  if (!engine) {
    std::println("the Incant editor's cases are skipped, as there is no text engine: {}", engine.error());
    if (editors == "engine") {
      return ::test::kSkipExitCode;
    }
  }
  for (const auto list : {List::Recent, List::Search}) {
    if (argc > 2 && std::string_view(argv[2]) != (list == List::Recent ? "recent" : "search")) {
      continue;
    }
    if (editors.empty() || editors == "built-in") {
      tellsOfTheChange(*capture, list);
    }
    if (engine && (editors.empty() || editors == "engine")) {
      takesOver(*capture, list);
    }
  }
  if (!engine) {
    return ::test::kSkipExitCode;
  }
  std::println("preview-edit-recent: all checks passed");
  return 0;
}
