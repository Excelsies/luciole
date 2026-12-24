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

  // Programs that take the place of git and of the engine, and only note that they were started.
  class Noted {
  public:
    explicit Noted(const Files& files) : m_folder(files.folder / "programs"), m_note(m_folder / "started") {
      std::filesystem::create_directory(m_folder);
      for (const auto* name : {"git", "incant-engine"}) {
        std::ofstream(m_folder / name) << "#!/bin/sh\necho " << name << " >> '" << m_note.native() << "'\nexit 1\n";
        std::filesystem::permissions(m_folder / name, std::filesystem::perms::owner_all);
      }
      set("PATH", m_folder.native() + ":" + m_path);
      set("INCANT_ENGINE", (m_folder / "incant-engine").native());
    }
    ~Noted() {
      set("PATH", m_path);
      set("INCANT_ENGINE", m_engine);
    }
    Noted(const Noted&) = delete;
    Noted& operator=(const Noted&) = delete;
    Noted(Noted&&) = delete;
    Noted& operator=(Noted&&) = delete;

    std::string started() const {
      std::ifstream in(m_note);
      return {std::istreambuf_iterator<char>(in), {}};
    }

  private:
    static std::string get(const char* name) {
      const char* value = std::getenv(name);
      return value != nullptr ? value : "";
    }
    static void set(const char* name, const std::string& value) {
      TEST_CHECK((value.empty() ? ::unsetenv(name) : ::setenv(name, value.c_str(), 1)) == 0);
    }

    std::string m_path = get("PATH");
    std::string m_engine = get("INCANT_ENGINE");
    std::filesystem::path m_folder;
    std::filesystem::path m_note;
  };

  // With both settings off, looking at text files and editing one starts no program, and the built-in editor is the
  // one that opens.
  void startsNothingWhenOff(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    for (const auto* name : {"a.txt", "b.txt", "c.txt"}) {
      repository.write(name, "one\n");
    }
    repository.commit();
    repository.write("a.txt", "two\n");
    const Noted noted(files);
    {
      Page page(files, capture, repository.folder);
      page.editor->setUsesEngine(false);
      page.diff->setOn(false);
      for (const auto* name : {"b.txt", "c.txt", "a.txt"}) {
        page.visit(name);
        page.idle();
        TEST_CHECK(page.bar().enableAvailable && !page.state().offered);
      }
      page.click(page.slot().enableEditingButton());
      page.frames([&] { return page.editor->textFocused(); });
      TEST_CHECK(page.text() == nullptr);
      page.type("un");
      TEST_CHECK(page.key('s', KeyMod::Ctrl));
      page.frames([&] { return files.read("repo/a.txt") == "untwo\n"; });
      page.idle();
      TEST_CHECK(noted.started().empty());
      // Turned on, each of them starts its program: the notes tell.
      page.click(page.slot().stopEditingButton());
      page.frames([&] { return page.offered(); });
      page.diff->setOn(true);
      page.frames([&] { return noted.started().contains("git"); });
      TEST_CHECK(!noted.started().contains("engine"));
      page.editor->setUsesEngine(true);
      page.frames([&] { return page.bar().enableAvailable; });
      page.click(page.slot().enableEditingButton());
      page.frames([&] { return noted.started().contains("engine"); });
    }
  }

  // Turned off while they are in use: the text that is edited stays until it is saved and closed, a view of changes
  // gives its place back, and then no engine runs. Turned on again, both are there without another look at the file.
  void turnsOffWhileInUse(::test::SceneCapture& capture) {
    const Files files;
    const Repository repository(files.folder / "repo");
    repository.write("a.txt", "one\n");
    repository.commit();
    files.write("repo/large.txt", std::string(2 << 20U, '\n'));
    Page page(files, capture, repository.folder);
    page.startEditing("a.txt");
    page.type("un");
    page.editor->setUsesEngine(false);
    page.idle();
    TEST_CHECK(page.text() != nullptr && page.editor->unsaved() && engines() == 1 && page.held() == "unone\n");
    TEST_CHECK(page.key('s', KeyMod::Ctrl));
    page.frames([&] { return !page.editor->unsaved(); });
    TEST_CHECK(files.read("repo/a.txt") == "unone\n");
    page.click(page.slot().stopEditingButton());
    page.frames([&] { return page.bar().enableAvailable && page.state().available && engines() == 0; });

    page.openChanges("a.txt");
    TEST_CHECK(engines() == 1);
    page.diff->setOn(false);
    page.frames([&] { return page.offered() && engines() == 0; });
    page.idle();
    TEST_CHECK(!page.diff->isOpen() && !page.state().offered && !page.slot().showChangesButton().visible());
    // While the texts are read, too.
    page.diff->setOn(true);
    page.frames([&] { return page.state().available; });
    page.click(page.slot().showChangesButton());
    page.diff->setOn(false);
    page.idle();
    TEST_CHECK(!page.diff->isOpen() && !page.state().offered && page.offered());
    page.frames([&] { return engines() == 0; });

    page.click(page.slot().enableEditingButton());
    page.frames([&] { return page.editor->textFocused(); });
    TEST_CHECK(page.text() == nullptr && engines() == 0);
    page.click(page.slot().stopEditingButton());

    // A file that only the engine takes.
    page.visit("large.txt");
    TEST_CHECK(!page.bar().enableAvailable);
    page.editor->setUsesEngine(true);
    page.frames([&] { return page.bar().enableAvailable; });
    page.editor->setUsesEngine(false);
    page.idle();
    TEST_CHECK(!page.bar().enableAvailable);
  }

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
  startsNothingWhenOff(*capture);
  turnsOffWhileInUse(*capture);
  keepsUnsavedText(*capture);
  for (const int between : {0, 1, 3, 10}) {
    opensOneOfTwo(*capture, true, between);
    opensOneOfTwo(*capture, false, between);
  }
  sharesTheEngine(*capture);
  return 0;
}
