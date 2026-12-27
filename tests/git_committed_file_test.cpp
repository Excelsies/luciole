#include "git/committed_file.h"
#include "git/git_program.h"
#include "git_repository.h"
#include "temp_folder.h"

#include <chrono>
#include <print>
#include <thread>

using namespace std::chrono_literals;
using luciole::CancelToken;
using luciole::test::readFile;
using luciole::test::Repository;
using luciole::test::writeFile;
namespace git = luciole::git;
namespace fs = std::filesystem;

namespace {
  constexpr std::size_t kLimit = std::size_t{1024} * 1024;

  git::FileStatus examine(const fs::path& file) { return git::examine(file, CancelToken()); }

  void is(const git::FileStatus& status, git::FileState state) {
    if (status.state != state) {
      std::println("state {} for {}: {}", static_cast<int>(status.state), status.path.string(), status.detail);
    }
    TEST_CHECK(status.state == state);
  }

  // The committed text of a file that has one.
  std::string committed(const git::FileStatus& status) {
    const auto read = git::readCommitted(status, kLimit, CancelToken());
    if (!read) {
      std::println("not read: {}", read.error().detail);
    }
    TEST_CHECK(read && read->bytes && read->renamedFrom.empty());
    return *read->bytes;
  }

  void tellsStatesApart(const fs::path& base) {
    const Repository repo(base / "states");
    repo.write("same.txt", "one\n");
    repo.write("folder/longer.txt", "one\n");
    repo.write("folder/other.txt", "one\n");
    repo.write("empty.txt", "");
    repo.commit();
    repo.write("folder/longer.txt", "one and more\n");
    repo.write("folder/other.txt", "two\n");
    repo.write("new.txt", "new\n");
    is(examine(repo.folder / "same.txt"), git::FileState::Unchanged);
    is(examine(repo.folder / "empty.txt"), git::FileState::Unchanged);
    const auto longer = examine(repo.folder / "folder/longer.txt");
    is(longer, git::FileState::Changed);
    TEST_CHECK(longer.size == 4 && longer.path == "folder/longer.txt" && committed(longer) == "one\n");
    const auto other = examine(repo.folder / "folder/other.txt"); // as many bytes as before
    is(other, git::FileState::Changed);
    TEST_CHECK(committed(other) == "one\n");
    const auto added = examine(repo.folder / "new.txt");
    is(added, git::FileState::New);
    const auto none = git::readCommitted(added, kLimit, CancelToken());
    TEST_CHECK(none && !none->bytes);
    // Staged or not makes no difference: the last commit counts.
    repo.git({"add", "-A"});
    is(examine(repo.folder / "folder/other.txt"), git::FileState::Changed);
    is(examine(repo.folder / "new.txt"), git::FileState::New);

    writeFile(base / "alone/file.txt", "text\n");
    is(examine(base / "alone/file.txt"), git::FileState::Outside);
    is(examine(base / "alone/missing.txt"), git::FileState::Outside);
    is(examine(repo.folder / ".git/config"), git::FileState::Outside);
    // A folder that is only named like a repository's.
    writeFile(base / "alone/.git/note", "text\n");
    is(examine(base / "alone/file.txt"), git::FileState::Outside);
  }

  // Outside a repository nothing is run: the program found first in PATH would leave a trace.
  void runsNothingOutside(const fs::path& base) {
    const auto trace = base / "ran";
    writeFile(base / "bin/git", "#!/bin/sh\necho ran >> '" + trace.string() + "'\nexit 3\n");
    fs::permissions(base / "bin/git", fs::perms::owner_all);
    const std::string path = std::getenv("PATH");
    TEST_CHECK(::setenv("PATH", ((base / "bin").string() + ":" + path).c_str(), 1) == 0);
    writeFile(base / "outside/file.txt", "text\n");
    is(examine(base / "outside/file.txt"), git::FileState::Outside);
    TEST_CHECK(!fs::exists(trace));
    const auto within = examine(base / "states/same.txt");
    is(within, git::FileState::Unknown);
    TEST_CHECK(readFile(trace) == "ran\nran\n"); // the entry, then whether there is a commit
    TEST_CHECK(::setenv("PATH", (base / "nowhere").c_str(), 1) == 0);
    is(examine(base / "states/same.txt"), git::FileState::Unknown);
    TEST_CHECK(::setenv("PATH", path.c_str(), 1) == 0);
  }

  void takesOddNames(const fs::path& base) {
    const Repository repo(base / "names");
    const std::vector<std::string> names{
        "-dash",       "--output=x",  "a b",           "tab\there",       "line\nbreak",
        "quote\"and'", "*.txt",       ":(exclude)one", "bad\xFF\xFEname", "\xC3\xA9t\xC3\xA9",
        "[ab]",        "back\\slash", "HEAD",
    };
    for (const auto& name : names) {
      repo.write(name, "of " + name + "\n");
      repo.write("-folder/" + name, "in " + name + "\n");
    }
    repo.write("plain.txt", "plain\n");
    repo.commit();
    for (const auto& name : names) {
      repo.write(name, "changed\n");
      repo.write("-folder/" + name, "changed\n");
    }
    for (const auto& name : names) {
      const auto status = examine(repo.folder / name);
      is(status, git::FileState::Changed);
      TEST_CHECK(committed(status) == "of " + name + "\n");
      TEST_CHECK(committed(examine(repo.folder / "-folder" / name)) == "in " + name + "\n");
    }
    TEST_CHECK(!fs::exists(repo.folder / "x"));
    // Names that would match others as a pattern do not, once they are new themselves.
    const Repository pattern(base / "pattern");
    pattern.write("one.txt", "one\n");
    pattern.commit();
    pattern.write("*.txt", "star\n");
    is(examine(pattern.folder / "*.txt"), git::FileState::New);
  }

  void managesWithoutCommit(const fs::path& base) {
    const Repository repo(base / "unborn");
    repo.write("file.txt", "text\n");
    is(examine(repo.folder / "file.txt"), git::FileState::New);
    repo.git({"add", "-A"});
    const auto status = examine(repo.folder / "file.txt");
    is(status, git::FileState::New);
    const auto read = git::readCommitted(status, kLimit, CancelToken());
    TEST_CHECK(read && !read->bytes);
    // A branch that names a commit that is gone is not one without a commit.
    const Repository broken(base / "broken");
    broken.write("file.txt", "text\n");
    broken.commit();
    fs::remove_all(broken.folder / ".git/objects");
    fs::create_directories(broken.folder / ".git/objects");
    const auto lost = examine(broken.folder / "file.txt");
    is(lost, git::FileState::Unknown);
    TEST_CHECK(!lost.detail.empty());
  }

  void readsWorktreesSubmodulesAndLinks(const fs::path& base) {
    const Repository repo(base / "main");
    repo.write("file.txt", "first\n");
    repo.commit();
    repo.git({"worktree", "add", "-q", "-b", "other", (base / "worktree").string()});
    writeFile(base / "worktree/file.txt", "second\n");
    Repository::gitIn(base / "worktree", {"commit", "-q", "-am", "second"});
    writeFile(base / "worktree/file.txt", "third\n");
    TEST_CHECK(committed(examine(base / "worktree/file.txt")) == "second\n");
    is(examine(repo.folder / "file.txt"), git::FileState::Unchanged);

    const Repository outer(base / "outer");
    outer.write("top.txt", "top\n");
    outer.commit();
    outer.git({"submodule", "add", "-q", repo.folder.string(), "part"});
    outer.git({"commit", "-q", "-m", "part"});
    is(examine(outer.folder / "part/file.txt"), git::FileState::Unchanged);
    writeFile(outer.folder / "part/file.txt", "changed\n");
    TEST_CHECK(committed(examine(outer.folder / "part/file.txt")) == "first\n");
    // A file where the last commit has a submodule, a folder or a link.
    fs::remove_all(outer.folder / "part");
    outer.write("part", "now a file\n");
    is(examine(outer.folder / "part"), git::FileState::New);
    outer.write("folder/in.txt", "in\n");
    fs::create_symlink("top.txt", outer.folder / "link");
    outer.git({"add", "folder", "link"});
    outer.git({"commit", "-q", "-m", "more"});
    fs::remove_all(outer.folder / "folder");
    fs::remove(outer.folder / "link");
    outer.write("folder", "now a file\n");
    outer.write("link", "now a file\n");
    is(examine(outer.folder / "folder"), git::FileState::New);
    is(examine(outer.folder / "link"), git::FileState::New);
    // The text shown for a link is that of the file it names, and so is the version it is compared with.
    fs::create_directory_symlink(repo.folder, base / "way");
    repo.write("file.txt", "changed\n");
    TEST_CHECK(committed(examine(base / "way/file.txt")) == "first\n");
    fs::create_symlink(repo.folder / "file.txt", base / "alone-link");
    TEST_CHECK(committed(examine(base / "alone-link")) == "first\n");
  }

  void followsAStagedRename(const fs::path& base) {
    const Repository repo(base / "rename");
    std::string text;
    for (int i = 0; i < 40; ++i) {
      text += "line " + std::to_string(i) + "\n";
    }
    repo.write("-older name.txt", text);
    repo.write("third.txt", "third\n");
    repo.commit();
    repo.git({"mv", "--", "-older name.txt", "newer.txt"});
    repo.write("newer.txt", text + "one more\n");
    const auto status = examine(repo.folder / "newer.txt");
    is(status, git::FileState::New);
    const auto read = git::readCommitted(status, kLimit, CancelToken());
    TEST_CHECK(read && read->bytes == text && read->renamedFrom == "-older name.txt");
    const auto small = git::readCommitted(status, 100, CancelToken());
    TEST_CHECK(!small && small.error().problem == git::ReadProblem::TooLarge);
    // One that is not staged is a new file.
    repo.git({"reset", "-q"});
    const auto unstaged = git::readCommitted(examine(repo.folder / "newer.txt"), kLimit, CancelToken());
    TEST_CHECK(unstaged && !unstaged->bytes);
  }

  // A repository whose configuration and attributes name programs for all that git runs programs for.
  void startsNoProgram(const fs::path& base) {
    const auto trace = base / "started";
    const auto program = base / "start.sh";
    writeFile(program, "#!/bin/sh\necho \"$0 $*\" >> '" + trace.string() + "'\ncat\n");
    fs::permissions(program, fs::perms::owner_all);
    const Repository repo(base / "hostile");
    std::string text;
    for (int i = 0; i < 40; ++i) {
      text += "line " + std::to_string(i) + "\n";
    }
    repo.write("file.txt", text);
    repo.write("older.txt", text + "older\n");
    repo.write(".gitattributes", "*.txt diff=evil filter=evil merge=evil\n");
    repo.commit();
    repo.git({"mv", "older.txt", "newer.txt"});
    repo.write("file.txt", "changed\n");
    for (const auto* hook : {"post-index-change", "post-checkout", "pre-commit", "reference-transaction"}) {
      fs::create_directories(repo.folder / ".git/hooks");
      fs::copy_file(program, repo.folder / ".git/hooks" / hook, fs::copy_options::overwrite_existing);
    }
    const auto set = [&](const char* name) { repo.git({"config", name, program.string()}); };
    set("core.fsmonitor");
    set("core.pager");
    set("pager.cat-file");
    set("pager.ls-tree");
    set("pager.diff-index");
    set("core.sshCommand");
    set("core.askPass");
    set("core.editor");
    set("core.gitProxy");
    set("core.alternateRefsCommand");
    set("credential.helper");
    set("diff.external");
    set("diff.evil.command");
    set("diff.evil.textconv");
    set("filter.evil.clean");
    set("filter.evil.smudge");
    set("filter.evil.process");
    repo.git({"config", "filter.evil.required", "true"});
    repo.git({"config", "alias.ls-tree", "!" + program.string()});
    repo.git({"config", "alias.cat-file", "!" + program.string()});
    fs::remove(trace); // what setting up may have started
    const auto indexBefore = fs::last_write_time(repo.folder / ".git/index");
    const auto status = examine(repo.folder / "file.txt");
    TEST_CHECK(committed(status) == text);
    const auto renamed = git::readCommitted(examine(repo.folder / "newer.txt"), kLimit, CancelToken());
    TEST_CHECK(renamed && renamed->bytes == text + "older\n");
    if (fs::exists(trace)) {
      std::println("started: {}", readFile(trace));
    }
    TEST_CHECK(!fs::exists(trace) && fs::last_write_time(repo.folder / ".git/index") == indexBefore);
    // The trap works: a plain git falls into it, and fails on the filter.
    repo.git({"-c", "alias.look=!git status || true", "look"});
    TEST_CHECK(fs::exists(trace));
  }

  // Variables a shell or a hook left behind do not lead to another repository, and none names a program.
  void ignoresTheEnvironment(const fs::path& base) {
    const Repository repo(base / "environment");
    repo.write("file.txt", "right\n");
    repo.commit();
    repo.write("file.txt", "changed\n");
    const Repository other(base / "elsewhere");
    other.write("file.txt", "wrong\n");
    other.commit();
    const auto trace = base / "traced";
    const std::vector<std::pair<const char*, std::string>> all{
        {"GIT_DIR", (other.folder / ".git").string()},
        {"GIT_WORK_TREE", other.folder.string()},
        {"GIT_INDEX_FILE", (other.folder / ".git/index").string()},
        {"GIT_OBJECT_DIRECTORY", (other.folder / ".git/objects").string()},
        {"GIT_NAMESPACE", "x"},
        {"GIT_TRACE", trace.string()},
        {"GIT_EXTERNAL_DIFF", "/bin/false"},
    };
    for (const auto& [name, value] : all) {
      TEST_CHECK(::setenv(name, value.c_str(), 1) == 0);
    }
    const auto text = committed(examine(repo.folder / "file.txt"));
    for (const auto& [name, value] : all) {
      TEST_CHECK(::unsetenv(name) == 0);
    }
    TEST_CHECK(text == "right\n" && !fs::exists(trace));
  }

  // A partial clone does not have every version, and what it lacks is not fetched.
  void fetchesNothing(const fs::path& base) {
    const Repository repo(base / "source");
    repo.git({"config", "uploadpack.allowFilter", "true"});
    repo.write("file.txt", "first\n");
    repo.commit();
    Repository::gitIn(
        base, {"clone", "-q", "--no-checkout", "--filter=blob:none", "file://" + repo.folder.string(), "partial"}
    );
    writeFile(base / "partial/file.txt", "mine\n");
    const auto status = examine(base / "partial/file.txt");
    is(status, git::FileState::Unknown);
    TEST_CHECK(!status.detail.empty());
    TEST_CHECK(Repository::gitIn(base / "partial", {"rev-list", "--objects", "--missing=print", "HEAD"}).contains('?'));
  }

  // Neither what a partial clone lacks nor anything else is fetched, whatever this process was started with.
  void tellsGitToStayLocal(const fs::path& base) {
    writeFile(base / "told/git", "#!/bin/sh\nexec env\n");
    fs::permissions(base / "told/git", fs::perms::owner_all);
    const std::string path = std::getenv("PATH");
    TEST_CHECK(::setenv("PATH", ((base / "told").string() + ":" + path).c_str(), 1) == 0);
    TEST_CHECK(::setenv("GIT_ALLOW_PROTOCOL", "file:https", 1) == 0);
    const auto told = git::run(base, {"version"}, {.output = 100'000, .time = 5s}, {});
    TEST_CHECK(::setenv("PATH", path.c_str(), 1) == 0 && ::unsetenv("GIT_ALLOW_PROTOCOL") == 0);
    TEST_CHECK(told.has_value());
    const auto lines = "\n" + told->bytes;
    TEST_CHECK(lines.contains("\nGIT_NO_LAZY_FETCH=1\n") && lines.contains("\nGIT_ALLOW_PROTOCOL=\n"));
    TEST_CHECK(!lines.contains("file:https"));
  }

  void keepsToItsLimits(const fs::path& base) {
    const Repository repo(base / "limits");
    repo.write("file.txt", std::string(300'000, 'x'));
    repo.commit();
    repo.write("file.txt", "changed\n");
    const auto status = examine(repo.folder / "file.txt");
    const auto large = git::readCommitted(status, 299'999, CancelToken());
    TEST_CHECK(!large && large.error().problem == git::ReadProblem::TooLarge);
    TEST_CHECK(git::readCommitted(status, 300'000, CancelToken()).has_value());
    // The same bound holds in the runner, for output nobody announced.
    const auto poured = git::run(repo.folder, {"cat-file", "blob", status.object}, {.output = 1000, .time = 5s}, {});
    TEST_CHECK(!poured && poured.error().problem == git::RunProblem::TooMuch);
    auto gone = status;
    gone.object = std::string(40, '1');
    const auto missing = git::readCommitted(gone, kLimit, CancelToken());
    TEST_CHECK(!missing && missing.error().problem == git::ReadProblem::Missing && !missing.error().detail.empty());

    // A git that never ends is ended, on time and when it is cancelled.
    writeFile(base / "slow/git", "#!/bin/sh\necho start\nexec sleep 60\n");
    fs::permissions(base / "slow/git", fs::perms::owner_all);
    const std::string path = std::getenv("PATH");
    TEST_CHECK(::setenv("PATH", ((base / "slow").string() + ":" + path).c_str(), 1) == 0);
    auto start = std::chrono::steady_clock::now();
    const auto slow = git::run(repo.folder, {"version"}, {.output = 1000, .time = 200ms}, {});
    TEST_CHECK(!slow && slow.error().problem == git::RunProblem::TooLong);
    // What is known to be too large is not asked for.
    const auto unasked = git::readCommitted(status, 299'999, CancelToken());
    TEST_CHECK(!unasked && unasked.error().problem == git::ReadProblem::TooLarge);
    const CancelToken token;
    std::jthread cancel([&] {
      std::this_thread::sleep_for(100ms);
      token.cancel();
    });
    const auto cancelled = git::run(repo.folder, {"version"}, {.output = 1000, .time = 50s}, token);
    TEST_CHECK(!cancelled && cancelled.error().problem == git::RunProblem::Cancelled);
    TEST_CHECK(std::chrono::steady_clock::now() - start < 20s);
    // One that closes its output and stays.
    writeFile(base / "slow/git", "#!/bin/sh\nexec sleep 60 >&- 2>&-\n");
    const auto silent = git::run(repo.folder, {"version"}, {.output = 1000, .time = 200ms}, {});
    TEST_CHECK(!silent && silent.error().problem == git::RunProblem::TooLong);
    TEST_CHECK(::setenv("PATH", path.c_str(), 1) == 0);
  }

  void readsLongObjectNames(const fs::path& base) {
    const Repository repo(base / "sha256", {"--object-format=sha256"});
    repo.write("file.txt", "one\n");
    repo.commit();
    is(examine(repo.folder / "file.txt"), git::FileState::Unchanged);
    repo.write("file.txt", "two\n");
    TEST_CHECK(committed(examine(repo.folder / "file.txt")) == "one\n");
  }
} // namespace

int main() {
  if (!luciole::test::haveGit()) {
    std::println("skipped: there is no git");
    return 77;
  }
  luciole::test::isolateGit();
  const luciole::test::TempFolder temp("git-committed-file");
  const auto base = fs::canonical(temp.path());
  tellsStatesApart(base);
  runsNothingOutside(base);
  takesOddNames(base);
  managesWithoutCommit(base);
  readsWorktreesSubmodulesAndLinks(base);
  followsAStagedRename(base);
  startsNoProgram(base);
  ignoresTheEnvironment(base);
  fetchesNothing(base);
  tellsGitToStayLocal(base);
  keepsToItsLimits(base);
  readsLongObjectNames(base);
  return 0;
}
