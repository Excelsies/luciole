#include "app/page/project_uses.h"
#include "app/page/uses_dialog.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "fs/posix_fd.h"
#include "no_openat2.h"
#include "temp_folder.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

// The files of a project and the uses of a name in them: what git leaves out stays out, no setting of a repository
// starts a program, reads are bounded, and a search that is dropped leaves nothing behind.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole;
  using luciole::test::engine::program;
  using luciole::test::engine::Rig;

  struct Tree {
    luciole::test::TempFolder temp{"luciole-project"};
    fs::path root = temp.path() / "project";
    Tree() { fs::create_directories(root); }

    fs::path write(const fs::path& name, std::string_view bytes) const {
      fs::create_directories((root / name).parent_path());
      std::ofstream(root / name, std::ios::binary) << bytes;
      return root / name;
    }
    bool git(const std::string& arguments) const {
      return std::system(("git -C '" + root.native() + "' " + arguments + " >/dev/null 2>&1").c_str()) == 0;
    }
  };

  std::set<std::string> listed(const Project& project, ListedBy by) {
    auto files = listProject(project, CancelToken{});
    TEST_CHECK(!files.cut && files.by == by && files.unread.empty());
    return {files.names.begin(), files.names.end()};
  }

  void findsTheProject() {
    const Tree tree;
    const auto deep = tree.write("a/b/c.txt", "");
    TEST_CHECK(projectOf(deep).root == tree.root / "a/b" && !projectOf(deep).repository);
    fs::create_directory(tree.root / ".git");
    TEST_CHECK(projectOf(deep).root == tree.root && projectOf(deep).repository);
    tree.write("a/.git", "gitdir: elsewhere\n"); // as a worktree or a submodule has it
    TEST_CHECK(projectOf(deep).root == tree.root / "a" && projectOf(deep).repository);
  }

  void walksAFolder() {
    const Tree tree;
    tree.write("one.txt", "");
    tree.write("in/two.txt", "");
    tree.write(".hidden/three.txt", "");
    tree.write(".four", "");
    fs::create_directory_symlink(tree.temp.path(), tree.root / "link");
    fs::create_symlink(tree.root / "one.txt", tree.root / "five.txt");
    const std::set<std::string> expected{"in/two.txt", "one.txt"};
    tree.write("nested/.git/config", ""); // repositories of their own
    tree.write("nested/six.txt", "");
    tree.write("in/worktree/.git", "gitdir: elsewhere\n");
    tree.write("in/worktree/seven.txt", "");
    TEST_CHECK(listed({.root = tree.root, .repository = false}, ListedBy::NoRepository) == expected);
    // A repository git does not know is walked as well.
    fs::create_directory(tree.root / ".git");
    TEST_CHECK(listed({.root = tree.root, .repository = true}, ListedBy::FailedGit) == expected);
    CancelToken stopped;
    stopped.cancel();
    TEST_CHECK(listProject({.root = tree.root, .repository = false}, stopped).names.empty());
  }

  // A folder that cannot be read is told, and the others are walked.
  void walksPastAFolder() {
    const Tree tree;
    constexpr int kFolders = 20;
    for (int i = 0; i < kFolders; ++i) {
      tree.write(std::format("folder{}/a.rs", i), "total\n");
    }
    // Too deep for a path.
    Fd at(::open((tree.root / "folder7").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    const std::string deep(250, 'd');
    for (int i = 0; i < 20; ++i) {
      TEST_CHECK(::mkdirat(at.get(), deep.c_str(), 0700) == 0);
      at = Fd(::openat(at.get(), deep.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
      TEST_CHECK(at.valid());
    }
    const bool root = ::geteuid() == 0; // which reads everything
    tree.write("closed/b.rs", "total\n");
    TEST_CHECK(::chmod((tree.root / "closed").c_str(), 0) == 0);
    const auto files = listProject({.root = tree.root, .repository = false}, CancelToken{});
    const auto tooDeep = [](const auto& name) { return name.starts_with("folder7/d"); };
    TEST_CHECK(files.names.size() == kFolders + 1 + (root ? 1 : 0) && !files.cut);
    TEST_CHECK(std::ranges::count_if(files.names, tooDeep) == 1); // where the path ends, of whatever kind that is
    TEST_CHECK(files.unread == (root ? std::vector<std::string>{} : std::vector<std::string>{"closed/"}));
    if (const auto engine = program()) {
      std::optional<ProjectUses::End> end;
      const ProjectUses uses(
          *engine, "total", tree.root / "edited.rs", [](const auto&) {}, [&](const auto& ended) { end = ended; }
      );
      Rig::until([&] { return end.has_value(); });
      TEST_CHECK(end->leftOutCount == end->leftOut.size() && end->leftOutCount == (root ? 1 : 2));
      for (const auto& left : end->leftOut) {
        TEST_CHECK(left.why == (tooDeep(left.name) ? LeftOutFor::Reading : LeftOutFor::Folder));
      }
    }
    TEST_CHECK(::chmod((tree.root / "closed").c_str(), 0700) == 0);
    // Without its first folder there is nothing, and that is told as well.
    if (!root) {
      TEST_CHECK(::chmod(tree.root.c_str(), 0) == 0);
      const auto none = listProject({.root = tree.root, .repository = false}, CancelToken{});
      TEST_CHECK(::chmod(tree.root.c_str(), 0700) == 0);
      TEST_CHECK(none.names.empty() && none.unread == std::vector<std::string>{"./"});
    }
    // One that is gone is nobody's loss.
    TEST_CHECK(listProject({.root = tree.root / "gone", .repository = false}, CancelToken{}).unread.empty());
  }

  bool asksGit() {
    const Tree tree;
    if (!tree.git("init -q")) {
      std::println("skipped: git is not there");
      return false;
    }
    tree.write(".gitignore", "out/\n*.log\n");
    tree.write("kept.txt", "");
    tree.write("t\xC3\xA9st \"1\".txt", "");
    tree.write("out/made.txt", "");
    tree.write("a.log", "");
    TEST_CHECK(tree.git("add kept.txt"));
    tree.write("nested/inside.txt", ""); // a repository of its own
    TEST_CHECK(std::system(("git -C '" + (tree.root / "nested").native() + "' init -q").c_str()) == 0);
    // Every one of these would run a program, or point git elsewhere.
    const auto ran = tree.temp.path() / "ran";
    const auto script = tree.write("hook.sh", "#!/bin/sh\ntouch '" + ran.native() + "'\n");
    TEST_CHECK(::chmod(script.c_str(), 0700) == 0);
    TEST_CHECK(tree.git("config core.fsmonitor '" + script.native() + "'"));
    TEST_CHECK(tree.git("config core.hooksPath '" + tree.root.native() + "'"));
    TEST_CHECK(tree.git("config core.pager '" + script.native() + "'"));
    fs::remove(ran);
    TEST_CHECK(tree.git("ls-files") && fs::exists(ran)); // the setting is one that git obeys
    fs::remove(ran);
    g_setenv("GIT_DIR", "/nowhere", TRUE);
    const std::set<std::string> expected{".gitignore", "hook.sh", "kept.txt", "t\xC3\xA9st \"1\".txt"};
    TEST_CHECK(listed({.root = tree.root, .repository = true}, ListedBy::Git) == expected);
    g_unsetenv("GIT_DIR");
    TEST_CHECK(!fs::exists(ran));
    // Folders git cannot read, which it does not fail on. One that it ignores is not asked for.
    tree.write("shut/it's/a.txt", "");
    tree.write("shut: \"\xE9/b.txt", "");
    const std::vector<fs::path> shut{tree.root / "shut/it's", tree.root / "shut: \"\xE9", tree.root / "out"};
    for (const auto& folder : shut) {
      TEST_CHECK(::chmod(folder.c_str(), 0) == 0);
    }
    if (::geteuid() != 0) {
      auto files = listProject({.root = tree.root, .repository = true}, CancelToken{});
      TEST_CHECK(files.by == ListedBy::Git && !files.cut && files.names.size() == expected.size());
      std::ranges::sort(files.unread);
      TEST_CHECK(files.unread == (std::vector<std::string>{"shut/it's/", "shut: \"\xE9/"}));
    }
    for (const auto& folder : shut) {
      TEST_CHECK(::chmod(folder.c_str(), 0700) == 0);
    }
    return true;
  }

  void readsWithinBounds() {
    const Tree tree;
    std::vector<std::string> names;
    const auto add = [&](const std::string& name, std::string_view bytes) {
      tree.write(name, bytes);
      names.push_back(name);
    };
    add("edited.c", "wanted");
    add("no.c", "nothing");
    add("large.c", "wanted" + std::string(kProjectFileLimit, ' '));
    add("latin.c", "wanted \xE9");
    add("binary.c", std::string("wanted\0", 7));
    add("other.bin", std::string_view("\0\1\xE9", 3)); // without the name
    add("wide.c", std::string("\xFF\xFEw\0a\0n\0t\0e\0d\0", 14));
    add("wide-other.c", std::string("\xFE\xFF\0w\0a\0n\0t\0e\0d", 14));
    add("wide-without.c", std::string("w\0a\0n\0t\0", 8));
    add("sub/yes.c", "is wanted");
    fs::create_symlink(tree.root / "edited.c", tree.root / "link.c");
    TEST_CHECK(::mkfifo((tree.root / "pipe.c").c_str(), 0600) == 0);
    // The edited file under another name, and files behind links, also when these stay in the project.
    fs::create_hard_link(tree.root / "edited.c", tree.root / "other-name.c");
    fs::create_symlink("sub/yes.c", tree.root / "near.c");
    fs::create_directory_symlink("sub", tree.root / "folder-link");
    fs::create_directories(tree.temp.path() / "outside");
    std::ofstream(tree.temp.path() / "outside/far.c") << "wanted";
    fs::create_directory_symlink("../outside", tree.root / "way-out");
    for (const char* name :
         {"link.c", "pipe.c", "gone.c", "sub", "other-name.c", "near.c", "folder-link/yes.c", "way-out/far.c",
          "../outside/far.c", "yes.c/none.c"}) {
      names.emplace_back(name);
      TEST_CHECK(!projectFileIdentity(tree.root, name) || std::string_view(name) == "other-name.c");
    }
    TEST_CHECK(projectFileIdentity(tree.root, "sub/yes.c") && projectFileIdentity(tree.root, "no.c"));
    add("closed.c", "wanted");
    add("closed/in.c", "wanted");
    TEST_CHECK(::chmod((tree.root / "closed.c").c_str(), 0) == 0 && ::chmod((tree.root / "closed").c_str(), 0) == 0);
    auto read = readCandidates(tree.root, names, 0, "wanted", tree.root / "edited.c", CancelToken{});
    // Permission bits do not stop the superuser, who reads the closed ones too.
    const bool closed = ::geteuid() != 0;
    TEST_CHECK(read.files.size() == (closed ? 1U : 3U));
    TEST_CHECK(read.files[0].name == "sub/yes.c" && read.files[0].bytes == "is wanted");
    TEST_CHECK(closed || (read.files[1].name == "closed.c" && read.files[2].name == "closed/in.c"));
    TEST_CHECK(::chmod((tree.root / "closed").c_str(), 0700) == 0);
    TEST_CHECK(read.next == names.size());
    // What was not searched and has the name, or may have it. Nobody asks about binary files without it.
    std::map<std::string, LeftOutFor> leftOut;
    for (const auto& file : read.leftOut) {
      leftOut[file.name] = file.why;
    }
    TEST_CHECK(leftOut.size() == read.leftOut.size());
    if (closed) {
      TEST_CHECK(leftOut["closed.c"] == LeftOutFor::Reading && leftOut["closed/in.c"] == LeftOutFor::Reading);
    }
    TEST_CHECK(leftOut.size() == (closed ? 7U : 5U));
    TEST_CHECK(leftOut["large.c"] == LeftOutFor::Size && leftOut["latin.c"] == LeftOutFor::Text);
    TEST_CHECK(leftOut["binary.c"] == LeftOutFor::Text && leftOut["wide.c"] == LeftOutFor::Text);
    TEST_CHECK(leftOut["wide-other.c"] == LeftOutFor::Text);
    // A name that is wide itself, in a text without the letters of others.
    const std::vector<std::string> wide{"wide-name.c"};
    tree.write(wide[0], std::string("\xE9\0\x3D\xD8\0\xDE", 6)); // U+00E9 and U+1F600
    read = readCandidates(tree.root, wide, 0, "\u00E9\U0001F600", {}, CancelToken{});
    TEST_CHECK(read.files.empty() && read.leftOut.size() == 1 && read.leftOut[0].why == LeftOutFor::Text);
    read = readCandidates(tree.root, names, 0, "wanted\xFF", {}, CancelToken{}); // no name in any
    TEST_CHECK(std::ranges::none_of(read.leftOut, [](const auto& left) { return left.why == LeftOutFor::Text; }));
    read = readCandidates(tree.root, names, 0, "wanted", tree.root / "edited.c", CancelToken{});
    std::erase(names, "closed.c");
    std::erase(names, "closed/in.c");
    for (int i = 0; i < 6; ++i) {
      add(std::format("more{}.c", i), "wanted");
    }
    read = readCandidates(tree.root, names, 0, "wanted", tree.root / "edited.c", CancelToken{});
    TEST_CHECK(read.files.size() == 4 && read.next < names.size());
    read = readCandidates(tree.root, names, read.next, "wanted", {}, CancelToken{});
    TEST_CHECK(read.files.size() == 3 && read.next == names.size() && read.leftOut.empty());
    CancelToken stopped;
    stopped.cancel();
    TEST_CHECK(readCandidates(tree.root, names, 0, "wanted", {}, stopped).files.empty());
  }

  struct Heard {
    std::vector<ProjectUses::Found> found;
    std::optional<ProjectUses::End> end;
  };

  void findsUses() {
    const Tree tree;
    fs::create_directory(tree.root / ".git"); // git fails on it, and the folder is walked
    tree.write("lib.rs", "pub fn total() -> u32 { 1 }\n");
    tree.write("main.rs", "// total\nfn main() {\n    total(); total();\n}\n");
    tree.write("other.rs", "fn totally() {}\n");
    for (int i = 0; i < 9; ++i) {
      tree.write(std::format("many/{}.rs", i), "fn f() { total(); }\n");
    }
    const auto edited = tree.write("edited.rs", "fn g() { total(); }\n");
    Heard heard;
    ProjectUses search(
        *program(), "total", edited, [&](auto found) { heard.found.push_back(std::move(found)); },
        [&](const auto& end) {
          TEST_CHECK(!heard.end);
          heard.end = end;
        }
    );
    TEST_CHECK(search.pid() == 0); // no engine before there is a file for it
    int pid = 0;
    Rig::until([&] {
      pid = std::max(pid, search.pid());
      return heard.end.has_value();
    });
    TEST_CHECK(heard.end->failure.empty() && !heard.end->cut && heard.end->files == 13);
    TEST_CHECK(heard.found.size() == 11); // neither the edited file nor the one with another name
    for (const auto& found : heard.found) {
      TEST_CHECK(found.file == tree.root / found.name);
      const auto expected = found.name == "main.rs" ? 2U : 1U; // the comment is none
      TEST_CHECK(found.places.size() == expected);
    }
    TEST_CHECK(heard.end->by == ListedBy::FailedGit && heard.end->leftOutCount == 0);
    TEST_CHECK(pid != 0 && search.pid() == 0);
    Rig::until([&] { return ::kill(pid, 0) != 0; }); // the engine ends with the search
  }

  // This program as an engine that refuses every request.
  int refusingEngine() {
    for (std::array<char, 4> size{}; std::cin.read(size.data(), size.size());) {
      std::string frame(std::bit_cast<std::uint32_t>(size), '\0');
      std::cin.read(frame.data(), std::ssize(frame));
      const std::string_view failure("\0\7\0\0\0refused\0", 13);
      const auto length = std::bit_cast<std::array<char, 4>>(static_cast<std::uint32_t>(4 + failure.size()));
      std::cout << std::string_view(length.data(), 4) << frame.substr(0, 4) << failure << std::flush;
    }
    return 0;
  }

  // Names that are not UTF-8 are searched as well. What is not searched is counted, and named up to a number.
  void tellsWhatItLeavesOut() {
    const Tree tree;
    tree.write("caf\xE9.rs", "fn f() { total(); }\n");
    tree.write("sub\xE9/b.rs", "fn f() { total(); }\n");
    for (std::size_t i = 0; i < ProjectUses::kMostNamed + 5; ++i) {
      tree.write(std::format("many/{}.rs", i), "total \xE9");
    }
    const auto edited = tree.write("edited.rs", "");
    const auto search = [&](const std::string& name, const fs::path& engine) {
      Heard heard;
      const ProjectUses uses(
          engine, name, edited, [&](auto found) { heard.found.push_back(std::move(found)); },
          [&](const auto& end) { heard.end = end; }
      );
      Rig::until([&] { return heard.end.has_value(); });
      return heard;
    };
    auto heard = search("total", *program());
    TEST_CHECK(heard.end->failure.empty() && heard.found.size() == 2 && heard.end->by == ListedBy::NoRepository);
    TEST_CHECK(heard.end->leftOutCount == ProjectUses::kMostNamed + 5);
    TEST_CHECK(heard.end->leftOut.size() == ProjectUses::kMostNamed);
    // Files an engine does not take.
    const auto script = tree.temp.path() / "engine";
    std::ofstream(script)
        << "#!/bin/sh\nexec '"
        << fs::read_symlink("/proc/self/exe").native()
        << "' --refusing-engine\n";
    TEST_CHECK(::chmod(script.c_str(), 0700) == 0);
    fs::remove_all(tree.root / "many");
    heard = search("total", script);
    TEST_CHECK(heard.end->failure.empty() && heard.found.empty() && heard.end->leftOutCount == 2);
    for (const auto& file : heard.end->leftOut) {
      TEST_CHECK(file.name.ends_with(".rs") && file.why == LeftOutFor::Engine && file.reason == "refused");
    }
  }

  // Dropped while it runs, also from inside its own callback, it says nothing more and its engine ends.
  void stopsWhenDropped() {
    const Tree tree;
    for (int i = 0; i < 40; ++i) {
      tree.write(std::format("{}.rs", i), "fn f() { total(); }\n");
    }
    std::unique_ptr<ProjectUses> search;
    int pid = 0;
    int found = 0;
    search = std::make_unique<ProjectUses>(
        *program(), "total", tree.root / "edited.rs",
        [&](const auto&) {
          ++found;
          pid = search->pid();
          search.reset();
        },
        [](const auto&) { TEST_CHECK(false); }
    );
    Rig::until([&] { return found > 0; });
    Rig::until([&] { return ::kill(pid, 0) != 0; });
    waitForBackgroundJobs();
    Rig::pump();
    TEST_CHECK(found == 1);
  }

  // The dialog lists this text's uses at once and the other files' as they come; closing it ends the search.
  void listsUses(::test::SceneCapture& capture) {
    const Tree tree;
    tree.write(".git", ""); // the project is the whole tree
    tree.write("src/lib.rs", "pub fn total() -> u32 { 1 }\n");
    const auto file = Location::fromPath(tree.write("src/a/lib.rs", "as it was").native());
    incant::Places own;
    own.name = "total";
    own.places = {{.start = 7, .end = 12, .line = 2, .depth = 0, .kind = incant::PlaceKind::Use, .text = "a total"}};
    std::vector<std::pair<Location, std::uint32_t>> chosen;
    int changes = 0;
    const auto hooks = [&] {
      return UsesDialog::Hooks{
          .close = [] {},
          .changed = [&] { ++changes; },
          .chosen = [&](const TextTarget& to) { chosen.emplace_back(to.file, to.position); },
      };
    };
    const auto key = [](UsesDialog& dialog, std::uint32_t sym) {
      dialog.list().key({.sym = sym, .utf32 = 0, .modifiers = 0, .pressed = true});
    };
    {
      UsesDialog dialog(file, own, program(), hooks());
      const auto root = dialog.takeRoot();
      TEST_CHECK(dialog.searching() && dialog.list().count() == 2 && dialog.list().selected() == 1);
      root->setSize(600, 0);
      luciole::test::engine::keep(capture.capture(*root, 600, 480, 1), "uses-dialog-searching", 1);
      Rig::until([&] { return !dialog.searching(); });
      TEST_CHECK(dialog.list().count() == 4 && changes == 2);
      TEST_CHECK(dialog.list().item(0).text == "src/a/lib.rs" && dialog.list().item(2).text == "src/lib.rs");
      TEST_CHECK(dialog.list().item(0).path && dialog.list().item(2).path); // drawn name first
      luciole::test::engine::keep(capture.capture(*root, 600, 480, 1), "uses-dialog", 1);
      key(dialog, XKB_KEY_Return);
      key(dialog, XKB_KEY_Down);
      key(dialog, XKB_KEY_Return);
      const auto other = Location::fromPath((tree.root / "src/lib.rs").native());
      TEST_CHECK(chosen == (std::vector<std::pair<Location, std::uint32_t>>{{file, 7U}, {other, 7U}}));
    }
    // An engine that does not work is told, with what is known without it.
    {
      UsesDialog failed(file, own, "/bin/false", hooks());
      Rig::until([&] { return !failed.searching(); });
      TEST_CHECK(failed.list().count() == 2);
      const auto start = i18n::tr("editing.uses.failed", "reason", "the process ended");
      TEST_CHECK(failed.note().visible() && failed.note().text().starts_with(start));
    }
    // Without an engine there is this text only.
    UsesDialog alone(file, own, std::nullopt, hooks());
    TEST_CHECK(!alone.searching() && alone.list().count() == 2);
    // Closed while it searches, it says nothing more.
    changes = 0;
    {
      const UsesDialog closed(file, own, program(), hooks());
    }
    waitForBackgroundJobs();
    Rig::pump();
    TEST_CHECK(changes == 0);
  }

  // For a name the edited file does not declare: what declares it elsewhere. A single one is gone to by itself.
  void listsDeclarations(::test::SceneCapture& capture) {
    const Tree tree;
    if (!tree.git("init -q")) {
      std::println("skipped the declarations: git is not there");
      return;
    }
    tree.write("lib.rs", "pub fn total() -> u32 { 1 }\npub fn alone() {}\n");
    tree.write("more.rs", "use lib::alone;\npub mod inner { pub fn total() {} }\nfn g(alone: u32) { alone; }\n");
    const auto file = Location::fromPath(tree.write("main.rs", "fn main() { total(); }\n").native());
    const auto lib = Location::fromPath((tree.root / "lib.rs").native());
    std::vector<std::pair<Location, std::uint32_t>> chosen;
    std::unique_ptr<UsesDialog> dialog;
    std::unique_ptr<Flex> root;
    const auto open = [&](std::string name, const std::optional<fs::path>& engine) {
      const UsesDialog::Hooks hooks{
          .close = [] {},
          .changed = [] {},
          .chosen =
              [&](const TextTarget& to) {
                chosen.emplace_back(to.file, to.position);
                TEST_CHECK(to.name == "alone" && to.line == 1 && to.identity.has_value());
                dialog.reset(); // from inside its own call
              },
      };
      dialog = std::make_unique<UsesDialog>(
          file, incant::Places{.of = incant::PlacesOf::Declarations, .name = std::move(name), .places = {}}, engine,
          hooks
      );
      root = dialog->takeRoot();
      root->setSize(600, 0);
      Rig::until([&] { return !dialog || !dialog->searching(); });
    };
    // Neither the import nor the parameter counts.
    open("alone", program());
    TEST_CHECK(!dialog && (chosen == std::vector<std::pair<Location, std::uint32_t>>{{lib, 35U}}));
    open("total", program());
    TEST_CHECK(dialog && dialog->list().count() == 4 && dialog->list().title() == "Found: 2" && chosen.size() == 1);
    luciole::test::engine::keep(capture.capture(*root, 600, 480, 1), "declarations-dialog", 1);
    open("nowhere", program());
    TEST_CHECK(dialog && dialog->list().count() == 0 && dialog->list().title() == "This project does not declare it.");
    TEST_CHECK(!dialog->note().visible());
    luciole::test::engine::keep(capture.capture(*root, 600, 480, 1), "declarations-dialog-none", 1);
    dialog->list().key({.sym = XKB_KEY_Return, .utf32 = 0, .modifiers = 0, .pressed = true});
    // It could be declared where the search cannot look.
    tree.write("latin.rs", "fn nowhere() {} // \xE9");
    open("nowhere", program());
    const auto leftOut = i18n::tr("editing.uses.left-out", "count", 1);
    const auto gitFailed = i18n::tr("editing.uses.git-failed");
    const auto says = [&](const std::string& note) {
      return dialog
          && dialog->list().title() == "Found: 0"
          && dialog->note().visible()
          && dialog->note().text() == note;
    };
    TEST_CHECK(says(leftOut));
    fs::remove(tree.root / "latin.rs");
    // Also for one in UTF-16.
    tree.write("wide.rs", std::string("n\0o\0w\0h\0e\0r\0e\0\n\0", 16));
    open("nowhere", program());
    TEST_CHECK(says(leftOut));
    std::ofstream(tree.root / ".git/config") << "[core\n"; // which git does not read
    open("nowhere", program());
    TEST_CHECK(says(leftOut + " " + gitFailed));
    luciole::test::engine::keep(capture.capture(*root, 600, 560, 1), "declarations-dialog-not-whole", 1);
    open("nowhere", "/bin/false"); // which no file goes to
    TEST_CHECK(says(leftOut + " " + gitFailed));
    tree.write("other.rs", "nowhere");
    open("nowhere", "/bin/false");
    const auto failed = i18n::tr("editing.uses.failed", "reason", "the process ended");
    TEST_CHECK(says(failed + " " + leftOut + " " + gitFailed));
    ProjectUses::End both;
    both.failure = "the process ended";
    both.cut = true;
    TEST_CHECK(aboutTheEnd(both) == failed + " " + i18n::tr("editing.uses.cut"));
    luciole::test::engine::keep(capture.capture(*root, 600, 560, 1), "declarations-dialog-failed", 1);
    fs::remove(tree.root / "other.rs");
    fs::remove(tree.root / "wide.rs");
    open("nowhere", program());
    TEST_CHECK(says(gitFailed));
    fs::remove_all(tree.root / ".git");
    TEST_CHECK(tree.git("init -q"));
    // A search that did not end well has not seen all, so nothing is gone to by itself.
    open("total", "/bin/false");
    TEST_CHECK(says(failed));
    open("total", std::nullopt);
    TEST_CHECK(dialog && chosen.size() == 1);
    // Nor one of a file with more uses than the engine tells, which may be declared after them.
    std::string many;
    for (std::size_t i = 0; i < ProjectUses::kMostInFile; ++i) {
      many += "nowhere;\n";
    }
    tree.write("many.rs", many + "fn nowhere() {}\n");
    open("nowhere", program());
    TEST_CHECK(says(i18n::tr("editing.uses.cut")));
    tree.write("many.rs", many.substr(many.find('\n') + 1)); // one less is all of them
    open("nowhere", program());
    TEST_CHECK(dialog && dialog->list().title() == "This project does not declare it." && !dialog->note().visible());
    fs::remove(tree.root / "many.rs");
    // The same goes for the text being edited, with a search or without.
    const UsesDialog::Hooks quiet{.close = [] {}, .changed = [] {}, .chosen = [](const auto&) {}, .listed = {}};
    for (const bool searches : {false, true}) {
      incant::Places own{.name = "nowhere", .places = {}};
      own.places.resize(ProjectUses::kMostInFile);
      UsesDialog uses(file, own, searches ? program() : std::nullopt, quiet);
      const auto shown = uses.takeRoot();
      Rig::until([&] { return !uses.searching(); });
      TEST_CHECK(uses.note().visible() && uses.note().text() == i18n::tr("editing.uses.cut"));
      own.places.pop_back();
      UsesDialog fewer(file, own, searches ? program() : std::nullopt, quiet);
      const auto other = fewer.takeRoot();
      Rig::until([&] { return !fewer.searching(); });
      TEST_CHECK(!fewer.note().visible());
    }
    // So the only one elsewhere is not gone to by itself either.
    incant::Places full{.of = incant::PlacesOf::Declarations, .name = "alone", .places = {}};
    full.places.resize(ProjectUses::kMostInFile);
    UsesDialog kept(file, full, program(), quiet);
    const auto keptRoot = kept.takeRoot();
    Rig::until([&] { return !kept.searching(); });
    TEST_CHECK(kept.list().count() == 2 && kept.note().text() == i18n::tr("editing.uses.cut"));
    // Neither has one that left out a file that is too large.
    tree.write("large.rs", std::string(kProjectFileLimit + 1, '\n'));
    open("alone", program());
    TEST_CHECK(dialog && dialog->list().count() == 2 && chosen.size() == 1);
    dialog->list().key({.sym = XKB_KEY_Return, .utf32 = 0, .modifiers = 0, .pressed = true});
    TEST_CHECK(!dialog && chosen.size() == 2);
  }

  // Git may name more folders it cannot read than are kept of what it says: then the list is not whole.
  void cutsComplaints() {
    const Tree tree;
    fs::create_directory(tree.root / ".git");
    const std::string path = g_getenv("PATH");
    g_setenv("PATH", ((tree.root / "bin").native() + ":" + path).c_str(), TRUE);
    for (const int folders : {10, 10'000}) {
      const auto git = tree.write(
          "bin/git",
          std::format(
              "#!/bin/sh\nseq {} | sed \"s/.*/warning: could not open directory 'some-folder-&\\/': Permission "
              "denied/\" >&2\n"
              "printf 'a.rs\\0'\n",
              folders
          )
      );
      TEST_CHECK(::chmod(git.c_str(), 0700) == 0);
      const auto files = listProject({.root = tree.root, .repository = true}, CancelToken{});
      TEST_CHECK(files.by == ListedBy::Git && files.names == std::vector<std::string>{"a.rs"});
      TEST_CHECK(files.cut == (folders > 10) && files.unread.front() == "some-folder-1/");
      TEST_CHECK(files.cut ? files.unread.size() < 10'000 : files.unread.size() == 10);
    }
    g_setenv("PATH", path.c_str(), TRUE);
  }

  // Dropped while git lists the project, git ends at once and nothing waits for it.
  void stopsListing() {
    const Tree tree;
    fs::create_directory(tree.root / ".git");
    const auto started = tree.temp.path() / "started";
    const auto git = tree.write("bin/git", "#!/bin/sh\necho $$ > '" + started.native() + "'\nexec sleep 25\n");
    TEST_CHECK(::chmod(git.c_str(), 0700) == 0);
    const std::string path = g_getenv("PATH");
    g_setenv("PATH", ((tree.root / "bin").native() + ":" + path).c_str(), TRUE);
    auto search = std::make_unique<ProjectUses>(
        "/bin/false", "total", tree.root / "edited.rs", [](const auto&) {}, [](const auto&) { TEST_CHECK(false); }
    );
    int pid = 0;
    Rig::until([&] {
      std::ifstream(started) >> pid;
      return pid != 0;
    });
    const auto start = std::chrono::steady_clock::now();
    search.reset();
    waitForBackgroundJobs();
    TEST_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
    TEST_CHECK(::kill(pid, 0) != 0);
    g_setenv("PATH", path.c_str(), TRUE);
  }

  void saysWhenItFails() {
    const Tree tree;
    tree.write("a.rs", "fn f() { total(); }\n");
    std::optional<ProjectUses::End> end;
    const ProjectUses broken(
        "/bin/false", "total", tree.root / "edited.rs", [](const auto&) { TEST_CHECK(false); },
        [&](const auto& e) { end = e; }
    );
    Rig::until([&] { return end.has_value(); });
    TEST_CHECK(!end->failure.empty());
    // What it says can still be read once it is dropped, as the dialog does first.
    std::unique_ptr<ProjectUses> dropped;
    std::string failure;
    dropped = std::make_unique<ProjectUses>(
        "/bin/false", "total", tree.root / "edited.rs", [](const auto&) { TEST_CHECK(false); },
        [&](const auto& e) {
          dropped.reset();
          failure = e.failure;
        }
    );
    Rig::until([&] { return dropped == nullptr; });
    TEST_CHECK(failure == end->failure && failure.size() > 15); // too long to be kept in the string itself
  }
} // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string_view(argv[1]) == "--refusing-engine") {
    return refusingEngine();
  }
  findsTheProject();
  walksAFolder();
  walksPastAFolder();
  const bool git = asksGit();
  readsWithinBounds();
  luciole::test::withoutOpenat2(readsWithinBounds); // folder by folder, with the same answers
  cutsComplaints();
  stopsListing();
  if (!program()) {
    return git ? 0 : 77;
  }
  findsUses();
  tellsWhatItLeavesOut();
  stopsWhenDropped();
  saysWhenItFails();
  std::string reason;
  if (const auto capture = ::test::SceneCapture::create(reason)) {
    setPalette(luciole::test::tiles::testPalette());
    listsUses(*capture);
    listsDeclarations(*capture);
  } else {
    std::println("skipped the dialog: {}", reason);
  }
  return 0;
}
