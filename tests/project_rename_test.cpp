#include "app/page/project_rename.h"
#include "app/page/rename_dialog.h"
#include "cpu_budget.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "temp_folder.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/place_list.h"

#include <chrono>
#include <csignal>
#include <fstream>
#include <functional>
#include <iterator>
#include <sys/stat.h>

// A new name in the files of a project: only the places chosen, only in files that are still the ones searched and are
// no links, and each file is the old one or the new one whenever the renaming ends.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole;
  using luciole::test::engine::program;
  using luciole::test::engine::Rig;
  using Check = PlaceList::Check;

  struct Tree {
    luciole::test::TempFolder temp{"luciole-rename"};
    fs::path root = temp.path() / "project";
    Tree() { fs::create_directories(root / ".git"); } // not one git knows, so the folders are walked

    fs::path write(const fs::path& name, std::string_view bytes) const {
      fs::create_directories((root / name).parent_path());
      std::ofstream(root / name, std::ios::binary) << bytes;
      return root / name;
    }
    std::string read(const fs::path& name) const {
      std::ifstream input(root / name, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
    // As a search finds it.
    RenameFile searched(const std::string& name, std::vector<std::uint32_t> starts) const {
      const auto identity = projectFileIdentity(root, name);
      TEST_CHECK(identity.has_value());
      return {.name = name, .identity = *identity, .starts = std::move(starts)};
    }
    // What is in the project besides the files a test wrote.
    std::size_t files() const {
      return static_cast<std::size_t>(std::ranges::count_if(fs::recursive_directory_iterator(root), [](const auto& at) {
        return !at.is_directory();
      }));
    }
  };

  struct Heard {
    std::vector<ProjectRename::Told> told;
    int ends = 0;
  };

  std::unique_ptr<ProjectRename>
  rename(const Tree& tree, std::vector<RenameFile> files, Heard& heard, const fs::path& engine = *program()) {
    return std::make_unique<ProjectRename>(
        engine, ProjectRename::Wanted{.root = tree.root, .from = "total", .to = "sum", .files = std::move(files)},
        [&heard](const auto& told) { heard.told.push_back(told); }, [&heard] { ++heard.ends; }
    );
  }

  void changesTheChosenPlaces() {
    const Tree tree;
    tree.write("a.rs", "\xEF\xBB\xBFtotal total\r\ntotal");
    TEST_CHECK(::chmod((tree.root / "a.rs").c_str(), 0640) == 0);
    tree.write("in/b.rs", "// total\nx total\n");
    Heard heard;
    const auto run = rename(tree, {tree.searched("a.rs", {13, 0}), tree.searched("in/b.rs", {11})}, heard);
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(heard.ends == 1 && heard.told.size() == 2);
    TEST_CHECK(heard.told[0].name == "a.rs" && heard.told[0].changed && heard.told[0].remark.empty());
    TEST_CHECK(heard.told[1].name == "in/b.rs" && heard.told[1].changed);
    TEST_CHECK(tree.read("a.rs") == "\xEF\xBB\xBFsum total\r\nsum" && tree.read("in/b.rs") == "// total\nx sum\n");
    struct stat info{};
    TEST_CHECK(::stat((tree.root / "a.rs").c_str(), &info) == 0 && (info.st_mode & 07777U) == 0640);
    TEST_CHECK(tree.files() == 2 && run->pid() == 0);
  }

  // A file that is not the searched one stays, and those after it are renamed in all the same.
  void leavesOtherFilesAlone() {
    const Tree tree;
    const auto outside = tree.temp.path() / "outside";
    fs::create_directories(outside);
    std::ofstream(outside / "f.rs") << "total";
    std::vector<RenameFile> files;
    for (const char* name : {"edited.rs", "same-text.rs", "gone.rs", "link.rs", "dir/f.rs", "linked.rs", "locked.rs"}) {
      tree.write(name, "total");
      files.push_back(tree.searched(name, {0}));
    }
    tree.write("not-there.rs", "a total");
    files.push_back(tree.searched("not-there.rs", {0})); // where the engine finds another text
    tree.write("last.rs", "total");
    files.push_back(tree.searched("last.rs", {0}));

    tree.write("edited.rs", "total and more");
    fs::remove(tree.root / "same-text.rs");
    tree.write("same-text.rs", "total"); // another file with the same bytes
    fs::remove(tree.root / "gone.rs");
    fs::rename(tree.root / "link.rs", outside / "link.rs"); // the very file, but outside
    fs::create_symlink(outside / "link.rs", tree.root / "link.rs");
    fs::rename(tree.root / "dir", outside / "dir");
    fs::create_directory_symlink(outside / "dir", tree.root / "dir");
    fs::create_hard_link(tree.root / "linked.rs", outside / "linked.rs");
    TEST_CHECK(::chmod((tree.root / "locked.rs").c_str(), 0400) == 0);

    Heard heard;
    const auto run = rename(tree, std::move(files), heard);
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(heard.told.size() == 9);
    for (const auto& told : heard.told) {
      std::println("{}: {} {}", told.name, told.changed, told.remark);
      const bool may = told.name == "last.rs" || (::geteuid() == 0 && told.name == "locked.rs");
      TEST_CHECK(told.changed == may && told.remark.empty() == may);
      // Found out before anything was read, but where the file is the same and only what is in it is not as said.
      TEST_CHECK(may || told.name == "not-there.rs" || told.remark == i18n::tr("editing.rename.changed"));
    }
    TEST_CHECK(tree.read("edited.rs") == "total and more" && tree.read("same-text.rs") == "total");
    TEST_CHECK(
        tree.read("link.rs") == "total" && tree.read("dir/f.rs") == "total" && tree.read("linked.rs") == "total"
    );
    TEST_CHECK(tree.read("not-there.rs") == "a total" && !fs::exists(tree.root / "gone.rs"));
    TEST_CHECK(tree.read("last.rs") == "sum");
  }

  // The file changes when it was read and is not written yet.
  void leavesWhatChangesMeanwhile() {
    const Tree tree;
    tree.write("a.rs", "total");
    Heard heard;
    const auto run = rename(tree, {tree.searched("a.rs", {0})}, heard);
    Rig::pump();
    waitForBackgroundJobs();
    TEST_CHECK(heard.ends == 0);
    tree.write("a.rs", "TOTAL");
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(!heard.told.front().changed && !heard.told.front().remark.empty() && tree.read("a.rs") == "TOTAL");
  }

  std::vector<RenameFile> many(const Tree& tree, int count) {
    std::vector<RenameFile> files;
    for (int i = 0; i < count; ++i) {
      const auto name = std::format("f{}.rs", i);
      tree.write(name, "total + total;\n");
      files.push_back(tree.searched(name, {0, 8}));
    }
    return files;
  }

  // Every file is the old one or the new one, and nothing else is there; how many are new.
  int renamed(const Tree& tree, int count) {
    int changed = 0;
    for (int i = 0; i < count; ++i) {
      const auto text = tree.read(std::format("f{}.rs", i));
      TEST_CHECK(text == "total + total;\n" || text == "sum + sum;\n");
      changed += text.starts_with("sum") ? 1 : 0;
    }
    TEST_CHECK(tree.files() == static_cast<std::size_t>(count));
    return changed;
  }

  void endsAtAnyTime() {
    constexpr int kFiles = 30;
    // Destroyed after some file, from inside its own call and between two of them.
    for (const std::size_t after : {0, 1, 7}) {
      for (const bool inside : {false, true}) {
        const Tree tree;
        Heard heard;
        std::unique_ptr<ProjectRename> run;
        run = std::make_unique<ProjectRename>(
            *program(),
            ProjectRename::Wanted{.root = tree.root, .from = "total", .to = "sum", .files = many(tree, kFiles)},
            [&](const auto& told) {
              heard.told.push_back(told);
              if (inside && heard.told.size() == after) {
                run.reset();
              }
            },
            [&] { ++heard.ends; }
        );
        Rig::until([&] { return heard.told.size() >= after; });
        run.reset();
        waitForBackgroundJobs();
        Rig::pump();
        TEST_CHECK(heard.ends == 0 && heard.told.size() == after);
        const auto changed = static_cast<std::size_t>(renamed(tree, kFiles));
        TEST_CHECK(changed == after || changed == after + 1); // the one that was being written
      }
    }
    // Stopped: the rest is told as not changed.
    {
      const Tree tree;
      Heard heard;
      const auto run = rename(tree, many(tree, kFiles), heard);
      Rig::until([&] { return heard.told.size() >= 3; });
      run->stop();
      Rig::until([&] { return heard.ends > 0; });
      TEST_CHECK(heard.told.size() == kFiles && heard.ends == 1);
      const auto changed = std::ranges::count_if(heard.told, [](const auto& told) { return told.changed; });
      TEST_CHECK(changed == renamed(tree, kFiles) && changed >= 3 && changed < kFiles);
      TEST_CHECK(heard.told.back().remark == i18n::tr("editing.rename.not-reached"));
    }
    // The engine is killed: what is done stays, and the rest is told with the reason.
    {
      const Tree tree;
      Heard heard;
      const auto run = rename(tree, many(tree, kFiles), heard);
      Rig::until([&] { return heard.told.size() >= 3; });
      TEST_CHECK(run->pid() > 0 && ::kill(run->pid(), SIGKILL) == 0);
      Rig::until([&] { return heard.ends > 0; });
      const auto changed = std::ranges::count_if(heard.told, [](const auto& told) { return told.changed; });
      TEST_CHECK(heard.told.size() == kFiles && changed == renamed(tree, kFiles) && changed < kFiles);
      TEST_CHECK(!heard.told.back().changed && heard.told.back().remark.contains("text engine stopped"));
    }
    // One that never works.
    const Tree tree;
    Heard heard;
    const auto run = rename(tree, many(tree, 2), heard, "/bin/false");
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(heard.told.size() == 2 && !heard.told[0].changed && !heard.told[1].changed && renamed(tree, 2) == 0);
  }

  void knowsNames() {
    TEST_CHECK(namesSomething("total") && namesSomething("größe") && namesSomething("--accent"));
    TEST_CHECK(namesSomething(std::string(1000, 'a')) && !namesSomething(std::string(1001, 'a')));
    for (const char* name : {"", "a b", " a", "a\n", "a\t", "a\xC2\xA0", "a\x7F", "\xFF"}) {
      TEST_CHECK(!namesSomething(name));
    }
  }

  struct DialogRig {
    std::optional<RenameChoice> choice;
    int changes = 0;
    std::unique_ptr<RenameDialog> dialog;
    std::unique_ptr<Flex> root;

    DialogRig(const fs::path& file, std::vector<incant::Place> own, const std::optional<fs::path>& engine) {
      dialog = std::make_unique<RenameDialog>(
          Location::fromPath(file.native()), incant::Places{.name = "total", .places = std::move(own)}, engine,
          RenameDialog::Hooks{
              .close = [] {},
              .changed = [this] { ++changes; },
              .start = [this](RenameChoice chosen) { choice = std::move(chosen); },
              .focus = [](InputArea&) {},
          }
      );
      root = dialog->takeRoot();
      root->setSize(600, 0);
    }
    void key(std::uint32_t sym) const { dialog->list().key({.sym = sym, .utf32 = 0, .modifiers = 0, .pressed = true}); }
    Check check(std::size_t index) const { return dialog->list().item(index).check; }
    void name(const std::string& text) const {
      dialog->field().setValue(text);
      dialog->field().inputArea()->dispatchKey(XKB_KEY_End, 0, 0, true, false);
    }
  };

  incant::Place place(std::uint32_t start, std::uint32_t line, std::string text) {
    return {
        .start = start,
        .end = start + 5,
        .line = line,
        .depth = 0,
        .kind = incant::PlaceKind::Use,
        .text = std::move(text)
    };
  }

  // Every place is listed and chosen, and each place and file can be left out.
  void asksForThePlaces(::test::SceneCapture& capture) {
    const Tree tree;
    tree.write("a/lib.rs", "pub fn total() {}\nfn f() { total(); }\n");
    tree.write("b/lib.rs", "total(); total();\n");
    const auto edited = tree.write("main.rs", "as it was, with total");
    DialogRig rig(edited, {place(3, 0, "a total"), place(20, 2, "b total")}, program());
    auto& list = rig.dialog->list();
    TEST_CHECK(rig.dialog->searching() && list.count() == 3 && !rig.dialog->renameButton().enabled());
    rig.dialog->field().setValue("sum");
    list.select(1);
    rig.key(XKB_KEY_space); // looks at the name again
    rig.key(XKB_KEY_space);
    TEST_CHECK(!rig.dialog->renameButton().enabled()); // the list has not all files yet
    Rig::until([&] { return !rig.dialog->searching(); });
    TEST_CHECK(list.count() == 9 && list.item(3).text == "a/lib.rs" && list.item(6).text == "b/lib.rs");
    for (std::size_t i = 0; i < list.count(); ++i) {
      TEST_CHECK(rig.check(i) == Check::On);
    }
    TEST_CHECK(rig.dialog->renameButton().enabled());
    TEST_CHECK(list.title() == "Chosen: 6 of 6 · Files: 3");

    // One place, a whole file, and back.
    list.select(1);
    rig.key(XKB_KEY_space);
    TEST_CHECK(rig.check(0) == Check::Some && rig.check(1) == Check::Off && rig.check(2) == Check::On);
    rig.key(XKB_KEY_Up); // to the file, which can be chosen here
    TEST_CHECK(list.selected() == 0);
    rig.key(XKB_KEY_space);
    TEST_CHECK(rig.check(0) == Check::On && rig.check(1) == Check::On);
    list.select(1);
    rig.key(XKB_KEY_space);
    list.select(3);
    rig.key(XKB_KEY_space);
    TEST_CHECK(rig.check(3) == Check::Off && rig.check(4) == Check::Off && rig.check(5) == Check::Off);
    list.select(8);
    rig.key(XKB_KEY_space);
    TEST_CHECK(list.title() == "Chosen: 2 of 6 · Files: 2");
    luciole::test::engine::keep(capture.capture(*rig.root, 600, 630, 1), "rename-dialog", 1);

    // A name that is none, or the same.
    for (const char* name : {"", "a b", "total"}) {
      rig.dialog->field().setValue(name);
      list.select(4);
      rig.key(XKB_KEY_space); // looks at the name again
      rig.key(XKB_KEY_space);
      TEST_CHECK(!rig.dialog->renameButton().enabled());
      rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
      TEST_CHECK(!rig.choice);
    }
    rig.dialog->field().setValue("sum");
    list.select(4);
    rig.key(XKB_KEY_space);
    rig.key(XKB_KEY_space);
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(rig.choice && rig.choice->to == "sum" && rig.choice->root == tree.root);
    TEST_CHECK(rig.choice->own == std::vector<std::uint32_t>{20});
    TEST_CHECK(rig.choice->files.size() == 1 && rig.choice->files[0].name == "b/lib.rs");
    TEST_CHECK(rig.choice->files[0].starts == std::vector<std::uint32_t>{0});
    TEST_CHECK(rig.choice->files[0].identity == projectFileIdentity(tree.root, "b/lib.rs"));

    // What became of it.
    TEST_CHECK(list.count() == 0 && !rig.dialog->renameButton().enabled());
    rig.dialog->tell({.name = "main.rs", .changed = true, .remark = "not saved yet"});
    TEST_CHECK(list.title() == "Renaming: 1 of 2");
    rig.dialog->tell({.name = "b/lib.rs", .changed = false, .remark = "It changed."});
    rig.dialog->ended();
    TEST_CHECK(list.title() == "Changed: 1 · Not changed: 1" && list.count() == 4);
    TEST_CHECK(list.item(0).text == "b/lib.rs" && list.item(1).text == "It changed.");
    TEST_CHECK(list.item(3).text == "main.rs · not saved yet");
    luciole::test::engine::keep(capture.capture(*rig.root, 600, 630, 1), "rename-dialog-ended", 1);
  }

  // The text being edited is one file, by whatever name it was opened.
  void listsTheEditedFileOnce() {
    const Tree tree;
    tree.write("main.rs", "total");
    tree.write("other.rs", "total");
    fs::create_symlink("main.rs", tree.root / "link.rs");
    const DialogRig rig(tree.root / "link.rs", {place(0, 0, "total")}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    const auto& list = rig.dialog->list();
    TEST_CHECK(list.count() == 4 && list.item(0).text == "link.rs" && list.item(2).text == "other.rs");
  }

  // A file with more uses than the engine tells is left out and said to be, also at the end.
  void leavesOutWhatItCannotList() {
    const Tree tree;
    std::string lines;
    for (int i = 0; i < 20'000; ++i) {
      lines += "total\n";
    }
    tree.write("long.txt", lines);
    tree.write("short.txt", "total\n");
    const auto edited = tree.write("main.rs", "");
    DialogRig rig(edited, {}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    TEST_CHECK(rig.dialog->list().count() == 2 && rig.dialog->list().title().contains("left out"));
    rig.dialog->field().setValue("sum");
    rig.dialog->list().select(1);
    rig.key(XKB_KEY_space);
    rig.key(XKB_KEY_space);
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(rig.choice && rig.choice->files.size() == 1 && rig.choice->own.empty());
    rig.dialog->tell({.name = "short.txt", .changed = true, .remark = ""});
    rig.dialog->ended();
    TEST_CHECK(rig.dialog->list().title() == "Changed: 1 · Not changed: 1");
    TEST_CHECK(rig.dialog->list().item(0).text == "long.txt");
  }

  // 5,000 places in 1,000 files, listed, chosen and renamed in.
  void growsWithTheProject() {
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const Tree tree;
    constexpr int kFiles = 1000;
    for (int i = 0; i < kFiles; ++i) {
      tree.write(std::format("d{}/f{}.rs", i % 20, i), "total;\ntotal;\ntotal;\ntotal;\ntotal;\n");
    }
    const auto edited = tree.write("main.rs", "");
    DialogRig rig(edited, {}, program());
    const auto start = std::chrono::steady_clock::now();
    Rig::until([&] { return !rig.dialog->searching(); });
    const auto listed = std::chrono::steady_clock::now();
    TEST_CHECK(rig.dialog->list().count() == 6000);
    rig.dialog->field().setValue("sum");
    const auto chosen = std::chrono::steady_clock::now();
    rig.key(XKB_KEY_space);
    rig.key(XKB_KEY_space);
    const double toggle = Milliseconds(std::chrono::steady_clock::now() - chosen).count() / 2;
    TEST_WITHIN_GUARD(toggle, 2);
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(rig.choice && rig.choice->files.size() == kFiles);
    Heard heard;
    const auto began = std::chrono::steady_clock::now();
    const auto run = rename(tree, std::move(rig.choice->files), heard);
    Rig::until([&] { return heard.ends > 0; });
    const auto ended = std::chrono::steady_clock::now();
    std::println("listed in {}, renamed in {}", Milliseconds(listed - start), Milliseconds(ended - began));
    TEST_CHECK(std::ranges::all_of(heard.told, [](const auto& told) { return told.changed; }));
    TEST_CHECK(heard.told.size() == kFiles && tree.read("d19/f999.rs") == "sum;\nsum;\nsum;\nsum;\nsum;\n");
  }
} // namespace

int main() {
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  Input::setValidateKeyMatcher([](std::uint32_t sym, std::uint32_t /*modifiers*/) { return sym == XKB_KEY_Return; });
  knowsNames();
  changesTheChosenPlaces();
  leavesOtherFilesAlone();
  leavesWhatChangesMeanwhile();
  endsAtAnyTime();
  asksForThePlaces(*capture);
  listsTheEditedFileOnce();
  leavesOutWhatItCannotList();
  growsWithTheProject();
  return 0;
}
