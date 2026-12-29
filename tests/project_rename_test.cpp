#include "app/page/project_rename.h"
#include "app/page/rename_dialog.h"
#include "cpu_budget.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "git_repository.h"
#include "i18n/i18n.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "temp_folder.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/place_list.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <linux/input-event-codes.h>
#include <map>
#include <set>
#include <sys/stat.h>
#include <thread>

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
    // Without git's own files in it, git does not know it, and the folders are walked.
    explicit Tree(bool known = false) {
      if (known) {
        const luciole::test::Repository made(root);
      } else {
        fs::create_directories(root / ".git");
      }
    }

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
    // Its permissions change after the search, which makes it another one than was searched. The time of that change
    // is told apart from that of the write at once on newer kernels only.
    const auto before = tree.searched("locked.rs", {0}).identity;
    for (int i = 0; i < 100 && (i == 0 || tree.searched("locked.rs", {0}).identity == before); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(i));
      TEST_CHECK(::chmod((tree.root / "locked.rs").c_str(), 0400) == 0);
    }
    // Read-only when it was searched, which the superuser may replace all the same.
    tree.write("read-only.rs", "total");
    TEST_CHECK(::chmod((tree.root / "read-only.rs").c_str(), 0400) == 0);
    files.push_back(tree.searched("read-only.rs", {0}));
    const bool locks = ::geteuid() != 0; // permission bits do not stop the superuser

    Heard heard;
    const auto run = rename(tree, std::move(files), heard);
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(heard.told.size() == 10);
    for (const auto& told : heard.told) {
      std::println("{}: {} {}", told.name, told.changed, told.remark);
      const bool may = told.name == "last.rs" || (!locks && told.name == "read-only.rs");
      TEST_CHECK(told.changed == may && told.remark.empty() == may);
      // Found out before anything was read, but where the file is the same and only what is in it is not as said.
      const char* const why = told.name == "read-only.rs" ? "editing.unavailable.read-only" : "editing.rename.changed";
      TEST_CHECK(may || told.name == "not-there.rs" || told.remark == i18n::tr(why));
    }
    TEST_CHECK(tree.read("edited.rs") == "total and more" && tree.read("same-text.rs") == "total");
    TEST_CHECK(
        tree.read("link.rs") == "total" && tree.read("dir/f.rs") == "total" && tree.read("linked.rs") == "total"
    );
    TEST_CHECK(tree.read("not-there.rs") == "a total" && !fs::exists(tree.root / "gone.rs"));
    TEST_CHECK(tree.read("last.rs") == "sum" && tree.read("locked.rs") == "total");
    TEST_CHECK(tree.read("read-only.rs") == (locks ? "total" : "sum"));
    struct stat info{};
    TEST_CHECK(::stat((tree.root / "read-only.rs").c_str(), &info) == 0 && (info.st_mode & 07777U) == 0400);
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
    // Stopped by whoever hears of that, it goes on telling why.
    std::vector<ProjectRename::Told> told;
    std::unique_ptr<ProjectRename> stopped;
    bool ended = false;
    stopped = std::make_unique<ProjectRename>(
        "/bin/false", ProjectRename::Wanted{.root = tree.root, .from = "total", .to = "sum", .files = many(tree, 2)},
        [&](const auto& one) {
          told.push_back(one);
          stopped->stop();
        },
        [&] { ended = true; }
    );
    Rig::until([&] { return ended; });
    TEST_CHECK(told.size() == 2 && told[1].remark == told[0].remark && told[0].remark == heard.told[0].remark);
    TEST_CHECK(told[0].remark != i18n::tr("editing.rename.not-reached"));
  }

  // Stopped while the engine does not answer, it waits no longer: whoever waits for the renaming could not go on.
  void stopsWithASilentEngine() {
    constexpr int kFiles = 30;
    for (const bool destroys : {false, true}) {
      const Tree tree;
      Heard heard;
      auto run = rename(tree, many(tree, kFiles), heard);
      Rig::until([&] { return heard.told.size() >= 3; });
      const int pid = run->pid();
      TEST_CHECK(pid > 0 && ::kill(pid, SIGSTOP) == 0);
      const auto start = std::chrono::steady_clock::now();
      while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(300)) {
        Rig::pump(); // to the next file, which the engine is asked for
      }
      TEST_CHECK(heard.ends == 0);
      if (destroys) {
        run.reset();
      } else {
        run->stop();
        run->stop();                 // once is enough
        TEST_CHECK(heard.ends == 0); // not from inside the call
        Rig::until([&] { return heard.ends > 0; });
        TEST_CHECK(heard.ends == 1 && heard.told.size() == kFiles && run->pid() == 0);
        TEST_CHECK(heard.told.back().remark == i18n::tr("editing.rename.not-reached"));
        TEST_CHECK(renamed(tree, kFiles) < kFiles);
      }
      Rig::until([&] { return ::kill(pid, 0) != 0; });
      TEST_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(8)); // an engine may be silent for 15
    }
    // From inside its own call.
    const Tree tree;
    Heard heard;
    std::unique_ptr<ProjectRename> run;
    run = std::make_unique<ProjectRename>(
        *program(), ProjectRename::Wanted{.root = tree.root, .from = "total", .to = "sum", .files = many(tree, kFiles)},
        [&](const auto& told) {
          heard.told.push_back(told);
          run->stop();
        },
        [&] { ++heard.ends; }
    );
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(heard.told.size() == kFiles && renamed(tree, kFiles) == 1);
  }

  // Stopped while the engine is asked, it tells nothing from inside that call, and nothing at all once it is gone.
  void saysNothingOnceItIsGone() {
    for (const bool goes : {false, true}) {
      const Tree tree;
      Heard heard;
      auto run = rename(tree, many(tree, 3), heard);
      Rig::until([&] { return run->pid() > 0; }); // started for the first file, which it is asked for at once
      TEST_CHECK(heard.told.empty());
      run->stop();
      TEST_CHECK(heard.told.empty() && heard.ends == 0);
      if (goes) {
        run.reset();
      }
      waitForBackgroundJobs();
      for (int i = 0; i < 20; ++i) {
        Rig::pump();
      }
      TEST_CHECK(heard.told.size() == (goes ? 0 : 3) && heard.ends == (goes ? 0 : 1) && renamed(tree, 3) == 0);
    }
  }

  // A large file whose new content is being written when the renaming is stopped or goes keeps its old one, unless the
  // new one is in place already.
  void leavesWhatIsBeingWritten() {
    const std::string words = "total and more words of a line\n";
    std::string before;
    while (before.size() < std::size_t{12} * 1024 * 1024) {
      before += words;
    }
    for (const bool destroys : {false, true}) {
      int kept = 0;
      for (int i = 0; i < 8; ++i) {
        const Tree tree;
        tree.write("large.rs", before);
        Heard heard;
        auto run = rename(tree, {tree.searched("large.rs", {0})}, heard);
        const auto entries = [&] { return std::distance(fs::directory_iterator(tree.root), {}); };
        const auto alone = entries();
        Rig::until([&] { return entries() > alone || heard.ends > 0; });
        if (destroys) {
          run.reset();
          waitForBackgroundJobs();
          Rig::pump();
        } else {
          run->stop();
          Rig::until([&] { return heard.ends > 0; });
          TEST_CHECK(heard.told.size() == 1 && heard.told[0].changed == tree.read("large.rs").starts_with("sum"));
          TEST_CHECK(heard.told[0].changed || heard.told[0].remark == i18n::tr("editing.rename.not-reached"));
        }
        const auto after = tree.read("large.rs");
        TEST_CHECK(entries() == alone && (after == before || after == "sum" + before.substr(5)));
        kept += after == before ? 1 : 0;
      }
      TEST_CHECK(kept > 0);
    }
  }

  // The folder of a file goes out of the project, with a link in its place, while the engine makes the new content.
  void leavesWhatWentOutOfTheProject() {
    const Tree tree;
    tree.write("first.rs", "total");
    tree.write("in/a.rs", "total");
    Heard heard;
    std::unique_ptr<ProjectRename> run;
    int pid = 0;
    run = std::make_unique<ProjectRename>(
        *program(),
        ProjectRename::Wanted{
            .root = tree.root,
            .from = "total",
            .to = "sum",
            .files = {tree.searched("first.rs", {0}), tree.searched("in/a.rs", {0})}
        },
        [&](const auto& told) {
          if (heard.told.empty()) {
            pid = run->pid();
            TEST_CHECK(pid > 0 && ::kill(pid, SIGSTOP) == 0);
          }
          heard.told.push_back(told);
        },
        [&] { ++heard.ends; }
    );
    Rig::until([&] { return pid != 0; });
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(300)) {
      Rig::pump(); // until the engine is asked for it
    }
    const auto outside = tree.temp.path() / "outside";
    fs::rename(tree.root / "in", outside);
    fs::create_directory_symlink(outside, tree.root / "in");
    TEST_CHECK(::kill(pid, SIGCONT) == 0);
    Rig::until([&] { return heard.ends > 0; });
    TEST_CHECK(tree.read("../outside/a.rs") == "total" && tree.read("first.rs") == "sum");
    TEST_CHECK(!heard.told[1].changed && heard.told[1].remark == i18n::tr("editing.rename.changed"));
  }

  // Another file takes the place of the searched one and gives it back, over and over: what is written is what was read
  // from the searched one.
  void takesNoOtherFilesText() {
    int changed = 0;
    int left = 0;
    for (int round = 0; round < 150; ++round) {
      const Tree tree;
      tree.write("in/a.rs", "total // searched");
      tree.write("in/searched", "");
      tree.write("other/a.rs", "total // another!");
      const auto file = tree.searched("in/a.rs", {0});
      std::atomic<bool> ended = false;
      std::thread swaps([&] {
        while (!ended) {
          TEST_CHECK(
              ::renameat2(
                  AT_FDCWD, (tree.root / "in").c_str(), AT_FDCWD, (tree.root / "other").c_str(), RENAME_EXCHANGE
              )
              == 0
          );
        }
      });
      Heard heard;
      const auto run = rename(tree, {file}, heard);
      Rig::until([&] { return heard.ends > 0; });
      ended = true;
      swaps.join();
      const bool inPlace = fs::exists(tree.root / "in/searched");
      TEST_CHECK(tree.read(inPlace ? "other/a.rs" : "in/a.rs") == "total // another!");
      const auto text = tree.read(inPlace ? "in/a.rs" : "other/a.rs");
      TEST_CHECK(text == (heard.told[0].changed ? "sum // searched" : "total // searched"));
      ++(heard.told[0].changed ? changed : left);
    }
    std::println("with another file in its place now and then: changed {}, left {}", changed, left);
    TEST_CHECK(changed > 0 && left > 0);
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
    InputArea* focused = nullptr;
    std::unique_ptr<RenameDialog> dialog;
    std::unique_ptr<Flex> root;

    DialogRig(const fs::path& file, std::vector<incant::Place> own, const std::optional<fs::path>& engine) {
      dialog = std::make_unique<RenameDialog>(
          Location::fromPath(file.native()), incant::Places{.name = "total", .places = std::move(own)}, engine,
          RenameDialog::Hooks{
              .close = [] {},
              .changed = [this] { ++changes; },
              .start = [this](RenameChoice chosen) { choice = std::move(chosen); },
              .focus = [this](InputArea& area) { focused = &area; },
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
    const Tree tree(true);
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
    rig.key(XKB_KEY_space);
    rig.dialog->field().setValue("other");
    TEST_CHECK(list.title() == "Renaming: 0 of 2" && !rig.dialog->renameButton().enabled());
    rig.dialog->tell({.name = "main.rs", .changed = true, .remark = "not saved yet"});
    TEST_CHECK(list.title() == "Renaming: 1 of 2");
    rig.dialog->tell({.name = "b/lib.rs", .changed = false, .remark = "It changed."});
    rig.dialog->ended();
    TEST_CHECK(list.title() == "Changed: 1 · Not changed: 1" && list.count() == 4);
    TEST_CHECK(list.item(0).text == "b/lib.rs" && list.item(1).text == "It changed.");
    TEST_CHECK(list.item(3).text == "main.rs · not saved yet");
    // The file that was not changed is a heading with a path, the title of the others is none.
    TEST_CHECK(list.item(0).path && list.item(2).heading && !list.item(2).path);
    // Nothing in it can be chosen any more, and nothing is started again.
    rig.choice.reset();
    for (std::size_t i = 0; i < list.count(); ++i) {
      list.select(i);
      rig.key(XKB_KEY_space);
      rig.key(XKB_KEY_Return);
    }
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(!rig.choice && list.count() == 4 && list.title() == "Changed: 1 · Not changed: 1");
    luciole::test::engine::keep(capture.capture(*rig.root, 600, 630, 1), "rename-dialog-ended", 1);
  }

  // The list from the field and back, by the keyboard alone, and why Enter does nothing.
  void isUsedByTheKeyboard() {
    const Tree tree;
    tree.write("lib.rs", "total;\n");
    const auto edited = tree.write("main.rs", "as it was");
    DialogRig rig(edited, {place(3, 0, "a total"), place(20, 2, "b total")}, program());
    auto& list = rig.dialog->list();
    auto& field = *rig.dialog->field().inputArea();
    const auto press = [&](std::uint32_t sym, std::uint32_t modifiers = 0) {
      auto& to = rig.focused != nullptr ? *rig.focused : field;
      to.dispatchKey(sym, 0, modifiers, true, false);
    };
    const auto says = [&](const char* key) { return list.title().ends_with(i18n::tr(key)); };
    press(XKB_KEY_Return);
    TEST_CHECK(!rig.choice && says("editing.rename.needs-name"));
    rig.dialog->field().setValue("sum");
    press(XKB_KEY_Return);
    TEST_CHECK(!rig.choice && says("editing.rename.wait"));
    Rig::until([&] { return !rig.dialog->searching(); });
    TEST_CHECK(!says("editing.rename.wait") && rig.dialog->renameButton().enabled());

    press(XKB_KEY_Down, KeyMod::Shift); // selects in the field
    TEST_CHECK(rig.focused == nullptr);
    press(XKB_KEY_Down);
    TEST_CHECK(rig.focused != nullptr && rig.focused != &field && rig.focused->focusable() && list.selected() == 0);
    press(XKB_KEY_Down);
    press(XKB_KEY_space);
    TEST_CHECK(rig.check(1) == Check::Off && rig.check(0) == Check::Some);
    press(XKB_KEY_Up);
    TEST_CHECK(list.selected() == 0 && rig.focused != &field);
    press(XKB_KEY_Up);
    TEST_CHECK(rig.focused == &field);
    press(XKB_KEY_Down);
    for (const std::size_t file : {0U, 3U}) {
      list.select(file);
      while (rig.check(file) != Check::Off) {
        press(XKB_KEY_space);
      }
    }
    press(XKB_KEY_Return);
    TEST_CHECK(!rig.choice && says("editing.rename.none-chosen"));
    press(XKB_KEY_space);
    TEST_CHECK(!says("editing.rename.none-chosen"));
    list.select(4);
    press(XKB_KEY_Return);
    TEST_CHECK(rig.choice && rig.choice->own.empty() && rig.choice->files.size() == 1);

    // Once, however often it is asked for, and Up stays in the list of what becomes of it.
    rig.choice.reset();
    const auto* const inList = rig.focused;
    rig.dialog->field().setValue("other");
    rig.dialog->list().onChosen(0);
    press(XKB_KEY_Up); // in a list that is empty until it ended
    rig.dialog->tell({.name = "lib.rs", .changed = true, .remark = {}});
    rig.dialog->ended();
    press(XKB_KEY_Return);
    press(XKB_KEY_Up);
    press(XKB_KEY_Up);
    TEST_CHECK(!rig.choice && rig.focused == inList);
  }

  // The text being edited is one file, by whatever name it was opened.
  void listsTheEditedFileOnce() {
    const Tree tree(true);
    tree.write("main.rs", "total");
    tree.write("other.rs", "total");
    fs::create_symlink("main.rs", tree.root / "link.rs");
    const DialogRig rig(tree.root / "link.rs", {place(0, 0, "total")}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    const auto& list = rig.dialog->list();
    TEST_CHECK(list.count() == 4 && list.item(0).text == "link.rs" && list.item(2).text == "other.rs");
    TEST_CHECK(list.item(0).path && list.item(2).path);
  }

  // Nobody but git tells which files are the user's own. Without it no other file is chosen, and the dialog says why.
  void choosesOnlyWhatGitKnows(::test::SceneCapture& capture) {
    for (const auto by : {ListedBy::Git, ListedBy::FailedGit, ListedBy::NoRepository}) {
      const Tree tree(true);
      tree.write(".gitignore", "node_modules\n");
      tree.write("node_modules/x/index.js", "total\n");
      tree.write("b.js", "total\n");
      tree.write("nested/c.js", "total\n");
      const luciole::test::Repository nested(tree.root / "nested");
      const auto edited = tree.write("a.js", "total");
      if (by == ListedBy::FailedGit) {
        std::ofstream(tree.root / ".git/config") << "[core\n";
      } else if (by == ListedBy::NoRepository) {
        fs::remove_all(tree.root / ".git");
      }
      DialogRig rig(edited, {place(0, 0, "total")}, program());
      Rig::until([&] { return !rig.dialog->searching(); });
      const auto& list = rig.dialog->list();
      const auto name = std::format("rename-dialog-{}", static_cast<int>(by));
      luciole::test::engine::keep(capture.capture(*rig.root, 600, 700, 1), name.c_str(), 1);
      const bool git = by == ListedBy::Git;
      TEST_CHECK(
          list.count() == (git ? 4U : 6U)
          && list.title() == (git ? "Chosen: 2 of 2 · Files: 2" : "Chosen: 1 of 3 · Files: 1")
      );
      std::map<std::string, Check> checks;
      for (std::size_t i = 0; i < list.count(); i += 2) {
        TEST_CHECK(rig.check(i) == rig.check(i + 1));
        checks[list.item(i).text] = rig.check(i);
      }
      TEST_CHECK(checks["a.js"] == Check::On && checks["b.js"] == (git ? Check::On : Check::Off));
      TEST_CHECK(git ? !checks.contains("node_modules/x/index.js") : checks["node_modules/x/index.js"] == Check::Off);
      TEST_CHECK(!checks.contains("nested/c.js"));
      const auto* const said = git    ? "editing.rename.listed-by-git"
          : by == ListedBy::FailedGit ? "editing.rename.git-failed"
                                      : "editing.rename.no-repository";
      TEST_CHECK(rig.dialog->note().text().contains(i18n::tr(said)));
      // What is chosen by hand is renamed in.
      rig.dialog->field().setValue("sum");
      for (std::size_t i = 0; !git && i < list.count(); ++i) {
        if (list.item(i).text == "b.js") {
          rig.dialog->list().select(i);
          rig.key(XKB_KEY_space);
          TEST_CHECK(rig.check(i) == Check::On && rig.check(i + 1) == Check::On);
        }
      }
      if (git) {
        rig.dialog->list().select(1);
        rig.key(XKB_KEY_space);
        rig.key(XKB_KEY_space);
      }
      rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
      TEST_CHECK(rig.choice && rig.choice->own.size() == 1 && rig.choice->files.size() == 1);
      TEST_CHECK(rig.choice->files[0].name == "b.js" && rig.choice->files[0].starts.size() == 1);
    }
  }

  // Files that have the name, or may have it, and were not searched are named with the reason, now and in the end.
  void namesWhatWasNotSearched(::test::SceneCapture& capture) {
    const Tree tree(true);
    tree.write("latin.rs", "total // \xE9");
    tree.write("caf\xE9.rs", "total // \xE9");
    tree.write("large.rs", std::string(kProjectFileLimit + 1, ' '));
    tree.write("binary", std::string("\0\1", 2));
    TEST_CHECK(::chmod(tree.write("closed.rs", "total").c_str(), 0) == 0);
    const auto edited = tree.write("main.rs", "total");
    DialogRig rig(edited, {place(0, 0, "total")}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    const auto& list = rig.dialog->list();
    luciole::test::engine::keep(capture.capture(*rig.root, 600, 700, 1), "rename-dialog-left-out", 1);
    const std::size_t closed = ::geteuid() == 0 ? 0 : 1; // root reads it, and finds a file to rename in
    const auto count = 3 + closed;
    TEST_CHECK(list.title().ends_with(std::format("left out: {}", count)));
    std::set<std::string> lines;
    const auto first = list.count() - count;
    TEST_CHECK(list.item(first - 1).heading && list.item(first - 1).check == Check::None);
    TEST_CHECK(!list.item(first - 1).path);
    for (auto i = first; i < list.count(); ++i) {
      lines.insert(list.item(i).text);
      TEST_CHECK(list.item(i).check == Check::None);
      rig.dialog->list().select(i);
      rig.key(XKB_KEY_space); // which is for nothing here
    }
    TEST_CHECK(lines.contains(std::format("latin.rs · {}", i18n::tr("editing.uses.not-text"))));
    TEST_CHECK(lines.contains(std::format("caf\uFFFD.rs · {}", i18n::tr("editing.uses.not-text"))));
    TEST_CHECK(lines.contains(std::format("large.rs · {}", i18n::tr("editing.uses.over-limit"))));
    TEST_CHECK(closed == 0 || lines.contains(std::format("closed.rs · {}", i18n::tr("editing.uses.unreadable"))));
    rig.dialog->field().setValue("sum");
    rig.dialog->list().select(1);
    rig.key(XKB_KEY_space);
    rig.key(XKB_KEY_space);
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(rig.choice && rig.choice->own.size() == 1);
    rig.dialog->tell({.name = "caf\xE9.rs", .changed = false, .remark = "Not this one."});
    rig.dialog->tell({.name = "main.rs", .changed = true, .remark = ""});
    rig.dialog->ended();
    TEST_CHECK(
        list.item(0).text == "caf\uFFFD.rs"
        && list.title() == std::format("Changed: 1 · Not changed: 1 · left out: {}", count)
    );
    TEST_CHECK(lines.contains(list.item(list.count() - 1).text) && list.count() == 4 + 1 + count);
  }

  // Rows that only tell something, and the headings over them, do nothing on a click or a key, before the renaming and
  // after it. On the row of a place both start it.
  void startsOnlyFromAPlace(::test::SceneCapture& capture) {
    const Tree tree(true);
    tree.write("latin.rs", "total // \xE9");
    const auto edited = tree.write("main.rs", "total");
    DialogRig rig(edited, {place(0, 0, "total")}, program());
    auto& list = rig.dialog->list();
    Rig::until([&] { return !rig.dialog->searching(); });
    rig.dialog->field().setValue("sum");
    list.select(1);
    rig.key(XKB_KEY_space); // looks at the name again
    rig.key(XKB_KEY_space);
    AnimationManager animations;
    Node scene;
    scene.setAnimationManager(&animations);
    auto* const shown = scene.addChild(std::move(rig.root));
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&scene);
    (void)capture.capture(*shown, 600, 700, 1);
    std::uint32_t serial = 0;
    const auto click = [&](std::size_t index) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&list, x, y);
      y += 30 + ((static_cast<float>(index) + 0.5F) * 24); // the rows under the title
      dispatcher.pointerEnter(x + 120, y, ++serial);
      (void)dispatcher.pointerButton(x + 120, y, BTN_LEFT, true, ++serial, 0, false);
      (void)dispatcher.pointerButton(x + 120, y, BTN_LEFT, false, ++serial, 0, false);
    };
    const auto tryAll = [&](std::size_t from) {
      for (auto i = from; i < list.count(); ++i) {
        click(i);
        list.select(i);
        rig.key(XKB_KEY_space);
        rig.key(XKB_KEY_Return);
        TEST_CHECK(!rig.choice);
      }
    };
    TEST_CHECK(list.count() == 4 && list.item(2).heading && rig.dialog->renameButton().enabled());
    tryAll(2);
    click(1); // a place, which this leaves out and takes in again
    TEST_CHECK(rig.check(1) == Check::Off);
    click(1);
    TEST_CHECK(rig.check(1) == Check::On && !rig.choice);
    list.select(1);
    rig.key(XKB_KEY_Return);
    TEST_CHECK(rig.choice);
    rig.choice.reset();
    rig.dialog->tell({.name = "main.rs", .changed = true, .remark = ""});
    rig.dialog->ended();
    const auto title = list.title();
    TEST_CHECK(list.count() == 4);
    for (std::size_t i = 0; i < list.count(); ++i) {
      TEST_CHECK(list.item(i).heading || list.item(i).informs);
    }
    tryAll(0);
    TEST_CHECK(list.title() == title);
    rig.root = nullptr;
  }

  // More than can be named are counted.
  void namesOnlySoMany() {
    const Tree tree(true);
    for (std::size_t i = 0; i < ProjectUses::kMostNamed + 7; ++i) {
      tree.write(std::format("{}.rs", i), "total \xE9");
    }
    const DialogRig rig(tree.write("main.rs", "total"), {place(0, 0, "total")}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    const auto& list = rig.dialog->list();
    TEST_CHECK(list.count() == 2 + 1 + ProjectUses::kMostNamed + 1 && list.title().ends_with("left out: 1007"));
    TEST_CHECK(list.item(list.count() - 1).text == "and 7 more");
  }

  // A file with more uses than the engine tells is left out and said to be, also at the end.
  void leavesOutWhatItCannotList() {
    const Tree tree(true);
    std::string lines;
    for (int i = 0; i < 20'000; ++i) {
      lines += "total\n";
    }
    tree.write("long.txt", lines);
    tree.write("short.txt", "total\n");
    const auto edited = tree.write("main.rs", "");
    DialogRig rig(edited, {}, program());
    Rig::until([&] { return !rig.dialog->searching(); });
    TEST_CHECK(rig.dialog->list().count() == 4 && rig.dialog->list().title().ends_with("left out: 1"));
    const auto line = std::format("long.txt · {}", i18n::tr("editing.rename.too-many"));
    TEST_CHECK(rig.dialog->list().item(3).text == line);
    rig.dialog->field().setValue("sum");
    rig.dialog->list().select(1);
    rig.key(XKB_KEY_space);
    rig.key(XKB_KEY_space);
    rig.dialog->field().inputArea()->dispatchKey(XKB_KEY_Return, 0, 0, true, false);
    TEST_CHECK(rig.choice && rig.choice->files.size() == 1 && rig.choice->own.empty());
    rig.dialog->tell({.name = "short.txt", .changed = true, .remark = ""});
    rig.dialog->ended();
    TEST_CHECK(rig.dialog->list().title() == "Changed: 1 · Not changed: 0 · left out: 1");
    TEST_CHECK(rig.dialog->list().count() == 4 && rig.dialog->list().item(3).text == line);
  }

  // 5,000 places in 1,000 files, listed, chosen and renamed in.
  void growsWithTheProject() {
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const Tree tree(true);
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
  luciole::test::isolateGit();
  Input::setValidateKeyMatcher([](std::uint32_t sym, std::uint32_t /*modifiers*/) { return sym == XKB_KEY_Return; });
  knowsNames();
  changesTheChosenPlaces();
  leavesOtherFilesAlone();
  leavesWhatChangesMeanwhile();
  endsAtAnyTime();
  stopsWithASilentEngine();
  saysNothingOnceItIsGone();
  leavesWhatIsBeingWritten();
  leavesWhatWentOutOfTheProject();
  takesNoOtherFilesText();
  if (!luciole::test::haveGit()) {
    std::println("skipped the dialog, as there is no git");
    return 0;
  }
  asksForThePlaces(*capture);
  isUsedByTheKeyboard();
  listsTheEditedFileOnce();
  choosesOnlyWhatGitKnows(*capture);
  namesWhatWasNotSearched(*capture);
  startsOnlyFromAPlace(*capture);
  namesOnlySoMany();
  leavesOutWhatItCannotList();
  growsWithTheProject();
  return 0;
}
