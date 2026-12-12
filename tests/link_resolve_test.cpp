#include "fs/cancel_token.h"
#include "fs/file_error.h"
#include "fs/link_resolve.h"
#include "temp_folder.h"
#include "test_check.h"

#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

// A symbolic link's final target is resolved once, by the system: through chains and folder links, with the target's
// own name, type and facts, or with the reason it has none.
namespace {
  namespace fs = std::filesystem;
  using luciole::LinkEnd;

  luciole::Location at(const fs::path& path) { return luciole::Location::fromPath(path.string()); }

  luciole::ResolvedLink resolve(const fs::path& link) { return luciole::resolveLink(at(link), luciole::CancelToken{}); }

  void write(const fs::path& path, const std::string& text) { std::ofstream(path) << text; }

  void aLinkToAFileHasTheTargetsOwnFacts(const fs::path& root) {
    write(root / "report.txt", "twelve bytes");
    fs::create_symlink("report.txt", root / "alias");
    const auto found = resolve(root / "alias");
    TEST_CHECK(found.end == LinkEnd::File);
    const auto real = fs::canonical(root / "report.txt");
    TEST_CHECK(found.target.location() == at(real));
    TEST_CHECK(found.target.name == "report.txt");
    TEST_CHECK(found.target.type == luciole::FileType::Regular && !found.target.symlink);
    TEST_CHECK(found.target.size == 12);
    TEST_CHECK(found.target.contentType && *found.target.contentType == "text/plain");
    TEST_CHECK(found.target.identity().has_value() && found.target.modifiedSeconds.has_value());
    TEST_CHECK(luciole::linkTargetUnchanged(found));
  }

  // The name and the type are the target's, not the link's.
  void theTargetsNameDecidesNotTheLinks(const fs::path& root) {
    write(root / "notes.md", "# Title\n");
    fs::create_symlink("notes.md", root / "picture.png");
    const auto found = resolve(root / "picture.png");
    TEST_CHECK(found.end == LinkEnd::File && found.target.name == "notes.md");
    TEST_CHECK(found.target.contentType && *found.target.contentType == "text/markdown");
  }

  // The system follows a chain, and a link in a folder's path, to the end.
  void chainsAndFolderLinksAreFollowedToTheEnd(const fs::path& root) {
    fs::create_directories(root / "real");
    write(root / "real" / "end.txt", "end");
    fs::create_directory_symlink("real", root / "shortcut");
    fs::create_symlink("shortcut/end.txt", root / "one");
    fs::create_symlink("one", root / "two");
    fs::create_symlink((root / "two").string(), root / "three");
    const auto found = resolve(root / "three");
    TEST_CHECK(found.end == LinkEnd::File);
    TEST_CHECK(found.target.location() == at(fs::canonical(root / "real" / "end.txt")));
  }

  void brokenLoopingAndForeignTargetsHaveNoFile(const fs::path& root) {
    fs::create_symlink("nowhere.txt", root / "broken");
    TEST_CHECK(resolve(root / "broken").end == LinkEnd::Missing);
    fs::create_symlink("broken", root / "onward");
    TEST_CHECK(resolve(root / "onward").end == LinkEnd::Missing);
    fs::create_symlink("itself", root / "itself");
    TEST_CHECK(resolve(root / "itself").end == LinkEnd::Loop);
    fs::create_symlink("pong", root / "ping");
    fs::create_symlink("ping", root / "pong");
    TEST_CHECK(resolve(root / "ping").end == LinkEnd::Loop);
    // A target below a file is as missing as one below nothing.
    write(root / "plain.txt", "x");
    fs::create_symlink("plain.txt/below", root / "below");
    TEST_CHECK(resolve(root / "below").end == LinkEnd::Missing);
    // A folder and a pipe are targets, but not files: neither is opened.
    fs::create_directory(root / "folder");
    fs::create_symlink("folder", root / "to-folder");
    TEST_CHECK(resolve(root / "to-folder").end == LinkEnd::NotFile);
    TEST_CHECK(::mkfifo((root / "pipe").c_str(), 0600) == 0);
    fs::create_symlink("pipe", root / "to-pipe");
    TEST_CHECK(resolve(root / "to-pipe").end == LinkEnd::NotFile);
  }

  void aTargetBehindAFolderThatCannotBeEnteredIsUnreachable(const fs::path& root) {
    if (::geteuid() == 0) {
      return; // root enters every folder
    }
    fs::create_directories(root / "locked");
    write(root / "locked" / "inside.txt", "x");
    fs::create_symlink("locked/inside.txt", root / "to-inside");
    fs::permissions(root / "locked", fs::perms::none);
    const auto end = resolve(root / "to-inside").end;
    fs::permissions(root / "locked", fs::perms::owner_all);
    TEST_CHECK(end == LinkEnd::Unreachable);
  }

  // What was resolved is the file, not the name: another file under the name, new bytes and a vanished file all
  // say the target is not the one resolved.
  void aChangedTargetIsNotTheOneResolved(const fs::path& root) {
    write(root / "target.txt", "first");
    fs::create_symlink("target.txt", root / "link");
    auto found = resolve(root / "link");
    TEST_CHECK(luciole::linkTargetUnchanged(found));
    write(root / "other.txt", "second");
    fs::rename(root / "other.txt", root / "target.txt");
    TEST_CHECK(!luciole::linkTargetUnchanged(found));

    found = resolve(root / "link");
    TEST_CHECK(luciole::linkTargetUnchanged(found));
    write(root / "target.txt", "first, then more");
    TEST_CHECK(!luciole::linkTargetUnchanged(found));

    found = resolve(root / "link");
    fs::remove(root / "target.txt");
    TEST_CHECK(!luciole::linkTargetUnchanged(found));
  }

  void onlyLocalLinksAreResolved() {
    bool refused = false;
    try {
      (void)luciole::resolveLink(luciole::Location::fromUri("sftp://example.invalid/a"), luciole::CancelToken{});
    } catch (const luciole::FileErrorException& error) {
      refused = error.error().kind == luciole::FileErrorKind::InvalidArgument;
    }
    TEST_CHECK(refused);
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("luciole-link-resolve");
  const auto& root = folder.path();
  aLinkToAFileHasTheTargetsOwnFacts(root);
  theTargetsNameDecidesNotTheLinks(root);
  chainsAndFolderLinksAreFollowedToTheEnd(root);
  brokenLoopingAndForeignTargetsHaveNoFile(root);
  aTargetBehindAFolderThatCannotBeEnteredIsUnreachable(root);
  aChangedTargetIsNotTheOneResolved(root);
  onlyLocalLinksAreResolved();
  std::println("link-resolve: all checks passed");
  return 0;
}
