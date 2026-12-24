#include "preview_diff_rig.h"
#include "ui/controls/engine_editor_view.h"

#include <csignal>

// The Incant editor and the view of changes together: they take turns in one preview, and share the engine between two.
namespace {
  using namespace luciole;
  using namespace luciole::test::changes;
  using luciole::test::Repository;

  struct Page : Rig {
    Page(const Files& files, ::test::SceneCapture& capture, const std::filesystem::path& folder)
        : Rig(files, capture, folder) {
      editor->setUsesEngine(true);
    }
    EngineEditorView* text() const { return dynamic_cast<EngineEditorView*>(slot().content()); }
    void startEditing(std::string_view name) {
      visit(name);
      TEST_CHECK(bar().enableAvailable);
      click(slot().enableEditingButton());
      frames([this] { return text() != nullptr && text()->settled() && editor->textFocused(); });
    }
    // All of the text, as a copy of it has it; the caret is at its start afterwards.
    std::string held() {
      TEST_CHECK(text() != nullptr);
      clipboard.text.reset();
      TEST_CHECK(key('a', KeyMod::Ctrl) && key('c', KeyMod::Ctrl));
      frames([this] { return clipboard.text.has_value(); });
      TEST_CHECK(key(XKB_KEY_Home, KeyMod::Ctrl));
      frames([this] { return text()->settled(); });
      return clipboard.text.value();
    }
  };

  // Nothing compares a file while its text is edited, so unsaved text is never replaced by a view; what is compared
  // later is the file as it was saved.
  void keepsUnsavedText(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    Page page(files, capture, repository.folder);
    page.startEditing("a.txt");
    page.type("un");
    page.frames([&] { return page.text()->settled(); });
    TEST_CHECK(page.editor->unsaved() && !page.state().offered && !page.slot().showChangesButton().visible());
    page.slot().onShowChanges();
    page.idle();
    TEST_CHECK(!page.diff->isOpen() && page.held() == "untwo\n" && page.editor->unsaved());
    page.click(page.slot().stopEditingButton());
    page.frames([&] { return page.question.has_value(); });
    TEST_CHECK(!page.diff->isOpen());
    page.answerSave();
    page.frames([&] { return page.offered() && page.state().available; });
    page.openChanges("a.txt");
    TEST_CHECK(page.state().added == 1 && page.state().removed == 1 && page.view()->newerLines() == 1);
    TEST_CHECK(files.read("repo/a.txt") == "untwo\n" && engines() == 1);
  }

  // Both buttons pressed before either has opened: one of them has the slot, and the other leaves nothing behind.
  void opensOneOfTwo(::test::SceneCapture& capture, bool editFirst, int between) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    repository.write("a.txt", "two\n");
    Page page(files, capture, repository.folder);
    page.look("a.txt");
    page.frames([&] { return page.bar().enableAvailable; });
    const auto press = [&](bool edit) { edit ? page.slot().onEnableEditing() : page.slot().onShowChanges(); };
    press(editFirst);
    for (int i = 0; i < between; ++i) {
      Page::pump();
    }
    press(!editFirst);
    page.frames([&] { return page.diff->isOpen() || page.text() != nullptr; });
    page.idle();
    const bool edits = page.editor->gate().editing();
    TEST_CHECK(edits != page.diff->isOpen());
    TEST_CHECK((page.text() != nullptr) == edits && (page.view() != nullptr) == page.diff->isOpen() && engines() == 1);
    if (edits) {
      page.frames([&] { return page.editor->textFocused(); });
      page.type("x");
      TEST_CHECK(page.held() == "xtwo\n");
      page.click(page.slot().stopEditingButton());
      page.frames([&] { return page.question.has_value(); });
      const auto question = std::exchange(page.question, std::nullopt);
      question->no();
      question->closed();
    } else {
      page.settle();
      TEST_CHECK(page.state().changes == 1 && !page.bar().editing);
      page.click(page.row().closeButton());
    }
    page.frames([&] { return page.offered() && page.state().available && engines() == 0; });
    TEST_CHECK(files.read("repo/a.txt") == "two\n");
  }

  // Two pages show the same file, one to edit it and one to see what changed.
  void sharesTheEngine(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\ntwo\n");
    repository.commit();
    repository.write("a.txt", "one\n2\n");
    Page left(files, capture, repository.folder);
    Page right(files, capture, repository.folder);
    left.startEditing("a.txt");
    right.openChanges("a.txt");
    TEST_CHECK(engines() == 1 && right.state().changes == 1);
    // What is typed is compared once it is saved.
    left.type("ten");
    left.frames([&] { return left.text()->settled(); });
    right.idle();
    TEST_CHECK(right.state().added == 1 && left.held() == "tenone\n2\n");
    left.saveKeys();
    right.frames([&] { return right.state().added == 2; });
    TEST_CHECK(right.diff->isOpen() && !left.editor->unsaved());
    keepForViewing(left.pixels, "together-editor.png");
    keepForViewing(right.pixels, "together-changes.png");
    // A change by another program reaches both.
    repository.write("a.txt", "from elsewhere\none\ntwo\n");
    left.frames([&] { return left.text()->lineCount() == 4; });
    right.frames([&] { return right.view()->newerLines() == 3 && right.state().removed == 0; });
    TEST_CHECK(right.state().added == 1 && !left.editor->unsaved() && left.bar().notice.empty());
    TEST_CHECK(left.held() == "from elsewhere\none\ntwo\n");
    // Either goes, and the engine stays for the other.
    right.click(right.row().closeButton());
    right.frames([&] { return right.offered(); });
    TEST_CHECK(engines() == 1);
    left.type("!");
    left.saveKeys();
    TEST_CHECK(files.read("repo/a.txt") == "!from elsewhere\none\ntwo\n");
    right.frames([&] { return right.state().available; });
    right.openChanges("a.txt");
    left.click(left.slot().stopEditingButton());
    left.frames([&] { return left.offered(); });
    TEST_CHECK(engines() == 1);
    right.view()->setIgnoreBlanks(true);
    right.settle();
    TEST_CHECK(right.diff->isOpen() && right.state().added == 1);
    // An engine that ends takes the view with it, and leaves the text to the editor's own rescue.
    left.startEditing("a.txt");
    left.type("?");
    left.frames([&] { return left.text()->settled(); });
    const auto program = incant::findEngine(incant::EnginePlaces::fromProcess()).value();
    TEST_CHECK(::kill(incant::Engine::shared(program).value()->pid(), SIGKILL) == 0);
    right.view()->setIgnoreBlanks(false);
    right.frames([&] { return !right.diff->isOpen(); });
    left.frames([&] { return left.bar().notice == i18n::tr("editing.engine.stopped-without-copy"); });
    TEST_CHECK(left.editor->unsaved() && left.text() != nullptr);
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture || !luciole::test::haveGit() || !incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped: {}", capture ? "no git or no engine" : reason);
    return 77;
  }
  luciole::test::isolateGit();
  setPalette(luciole::test::tiles::testPalette());
  keepsUnsavedText(*capture);
  for (const int between : {0, 1, 3, 10}) {
    opensOneOfTwo(*capture, true, between);
    opensOneOfTwo(*capture, false, between);
  }
  sharesTheEngine(*capture);
  return 0;
}
