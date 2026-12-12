#include "app/page/initial_archive.h"
#include "browser/browser_controller.h"
#include "event_loop/glib_poll_source.h"
#include "fs/archive_container.h"
#include "fs/location.h"
#include "table_fixture.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <poll.h>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// A file handed to the page at start opens in the archive browser by its name: a real archive always, an archive-like
// file only when its type is listed, and nothing while Browse Archives is off. Every file is a real one.
namespace {
  using luciole::ArchiveContainerSet;
  using luciole::Location;
  using luciole::startsInArchiveBrowser;
  namespace fs = std::filesystem;

  ArchiveContainerSet listing(std::initializer_list<std::string_view> names) {
    ArchiveContainerSet set;
    for (const auto name : names) {
      const auto index = luciole::archiveContainerByName(name);
      TEST_CHECK(index.has_value());
      set.set(*index);
    }
    return set;
  }

  // A real ZIP with one member, under `name`.
  Location archiveFile(const fs::path& folder, const std::string& name) {
    const auto path = folder / name;
    luciole::test::table::writeZip(path, {{"inside.txt", "text"}});
    return Location::fromPath(path.native());
  }

  void aRealArchiveOpensItsBrowser(const fs::path& folder) {
    const auto zip = archiveFile(folder, "data.zip");
    TEST_CHECK(startsInArchiveBrowser(zip, true, {}));
    TEST_CHECK(startsInArchiveBrowser(zip, true, listing({"jar"})));
    // Off, nothing opens there, whatever the file is
    TEST_CHECK(!startsInArchiveBrowser(zip, false, {}));
    TEST_CHECK(!startsInArchiveBrowser(zip, false, listing({"jar"})));
  }

  void anArchiveLikeFileNeedsItsTypeListed(const fs::path& folder) {
    for (const auto* name : {"app.jar", "book.epub"}) {
      const auto file = archiveFile(folder, name);
      const std::string_view type = std::string_view(name).substr(std::string_view(name).rfind('.') + 1);
      TEST_CHECK(startsInArchiveBrowser(file, true, listing({type})));
      TEST_CHECK(!startsInArchiveBrowser(file, true, {}));
      TEST_CHECK(!startsInArchiveBrowser(file, true, listing({type == "jar" ? "epub" : "jar"})));
      TEST_CHECK(!startsInArchiveBrowser(file, false, listing({type})));
    }
  }

  void otherFilesAndFoldersDoNot(const fs::path& folder) {
    std::ofstream(folder / "notes.txt") << "text";
    fs::create_directories(folder / "plain-folder");
    for (const auto* name : {"notes.txt", "plain-folder"}) {
      const auto location = Location::fromPath((folder / name).native());
      TEST_CHECK(!startsInArchiveBrowser(location, true, listing({"jar", "epub"})));
    }
  }

  // The decision follows the name, as the list does: a path that is not there, a folder with an archive's name and a
  // plain file of an archive-extra type (cpio needs nothing of this build) all start the browser.
  void theNameDecides(const fs::path& folder) {
    const auto missing = Location::fromPath((folder / "gone.zip").native());
    TEST_CHECK(!fs::exists(folder / "gone.zip"));
    TEST_CHECK(startsInArchiveBrowser(missing, true, {}));
    TEST_CHECK(!startsInArchiveBrowser(missing, false, {}));
    TEST_CHECK(!startsInArchiveBrowser(Location::fromPath((folder / "gone.txt").native()), true, {}));
    fs::create_directories(folder / "dir.zip");
    TEST_CHECK(startsInArchiveBrowser(Location::fromPath((folder / "dir.zip").native()), true, {}));
    std::ofstream(folder / "backup.cpio") << "text";
    const auto extra = Location::fromPath((folder / "backup.cpio").native());
    TEST_CHECK(startsInArchiveBrowser(extra, true, {}));
    TEST_CHECK(!startsInArchiveBrowser(extra, false, {}));
  }

  // Runs the default main context in short slices until `done`, at most five seconds.
  void pumpUntil(GlibPollSource& source, const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::vector<pollfd> fds;
      const auto start = source.addPollFds(fds);
      const int requested = source.pollTimeoutMs();
      TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
      source.dispatch(fds, start);
    }
  }

  struct Start {
    std::vector<Location> browsed;
    std::vector<Location> revealed;
    luciole::BrowserController browser{{}, false};
    GlibPollSource source;

    // Opens `path` as the page does at start.
    void open(const fs::path& path, bool browseArchives, const ArchiveContainerSet& openAsArchive) {
      TEST_CHECK(
          luciole::openStartPath(
              browser, Location::fromPath(path.native()).uri(),
              {.browseArchives = browseArchives,
               .openAsArchive = openAsArchive,
               .browse = [this](const Location& file) { browsed.push_back(file); },
               .reveal = [this](const Location& file) { revealed.push_back(file); }}
          )
      );
    }

    // Waits until the browser lists `folder`, or reports that it cannot.
    void listed(const fs::path& folder, luciole::DirectoryStatus status) {
      const auto where = Location::fromPath(folder.native());
      pumpUntil(source, [&] {
        const auto& snapshot = browser.model().snapshot();
        return snapshot.location == where && snapshot.status == status;
      });
    }

    // Lets any late callback arrive.
    void settle() {
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
      while (std::chrono::steady_clock::now() < end) {
        std::vector<pollfd> fds;
        const auto start = source.addPollFds(fds);
        TEST_CHECK(::poll(fds.data(), fds.size(), 10) >= 0);
        source.dispatch(fds, start);
      }
    }
  };

  // A file named like an archive that does not start in the archive browser opens its folder and is handed on to be
  // selected: a .jar whose type is not listed, and a real archive with Browse Archives off.
  void aFileOpensItsFolderWithTheFileRevealed(const fs::path& folder) {
    (void)archiveFile(folder, "lib.jar");
    (void)archiveFile(folder, "data.zip");
    struct Case {
      fs::path file;
      bool browseArchives;
      ArchiveContainerSet openAsArchive;
    };
    for (const auto& one : {Case{folder / "lib.jar", true, {}}, Case{folder / "data.zip", false, {}}}) {
      Start start;
      start.open(one.file, one.browseArchives, one.openAsArchive);
      start.listed(folder, luciole::DirectoryStatus::Ready);
      pumpUntil(start.source, [&] { return !start.revealed.empty(); });
      TEST_CHECK(start.revealed == std::vector{Location::fromPath(one.file.native())});
      TEST_CHECK(start.browsed.empty());
    }
  }

  // A file that starts in the archive browser opens its folder and is browsed, not revealed.
  void anArchiveOpensItsFolderAndIsBrowsed(const fs::path& folder) {
    for (const auto* name : {"data.zip", "lib.jar"}) {
      Start start;
      start.open(folder / name, true, listing({"jar"}));
      start.listed(folder, luciole::DirectoryStatus::Ready);
      pumpUntil(start.source, [&] { return !start.browsed.empty(); });
      TEST_CHECK(start.browsed == std::vector{Location::fromPath((folder / name).native())});
      TEST_CHECK(start.revealed.empty());
    }
  }

  // A plain file and a folder with a plain name take the synchronous route: the browser has the path as its location
  // as soon as the call returns, with no turn of the main loop, and nothing is handed on. A plain file is then not
  // listed as a folder, as in upstream.
  void aPlainPathOpensAtOnce(const fs::path& folder) {
    std::ofstream(folder / "notes.txt") << "text";
    fs::create_directories(folder / "plain-dir");
    for (const auto* name : {"notes.txt", "plain-dir"}) {
      Start start;
      start.open(folder / name, true, {});
      TEST_CHECK(start.browser.model().snapshot().location == Location::fromPath((folder / name).native()));
      start.settle();
      TEST_CHECK(start.browsed.empty() && start.revealed.empty());
    }
    Start start;
    start.open(folder / "notes.txt", true, {});
    start.listed(folder / "notes.txt", luciole::DirectoryStatus::Error);
  }

  // A folder opens itself, whatever its name, and a path that is not there reports the error for itself: neither
  // hands anything on.
  void aFolderAndAMissingPathOpenAsTheyAre(const fs::path& folder) {
    fs::create_directories(folder / "plain-folder");
    fs::create_directories(folder / "folder.zip");
    for (const auto* name : {"plain-folder", "folder.zip"}) {
      Start start;
      start.open(folder / name, true, {});
      start.listed(folder / name, luciole::DirectoryStatus::Ready);
      start.settle();
      TEST_CHECK(start.browsed.empty() && start.revealed.empty());
    }
    for (const auto* name : {"missing", "missing.zip"}) {
      Start start;
      start.open(folder / name, true, {});
      start.listed(folder / name, luciole::DirectoryStatus::Error);
      start.settle();
      TEST_CHECK(start.browsed.empty() && start.revealed.empty());
    }
  }

  // The same with a name of an archive-like type, listed or not: a folder named dir.jar opens as a folder and a missing
  // missing.jar reports its error; neither is browsed or revealed.
  void aContainerNameChangesNothingForFoldersAndMissingPaths(const fs::path& folder) {
    fs::create_directories(folder / "dir.jar");
    for (const auto& openAsArchive : {ArchiveContainerSet{}, listing({"jar"})}) {
      Start folderStart;
      folderStart.open(folder / "dir.jar", true, openAsArchive);
      folderStart.listed(folder / "dir.jar", luciole::DirectoryStatus::Ready);
      folderStart.settle();
      TEST_CHECK(folderStart.browsed.empty() && folderStart.revealed.empty());
      TEST_CHECK(!fs::exists(folder / "missing.jar"));
      Start missingStart;
      missingStart.open(folder / "missing.jar", true, openAsArchive);
      missingStart.listed(folder / "missing.jar", luciole::DirectoryStatus::Error);
      missingStart.settle();
      TEST_CHECK(missingStart.browsed.empty() && missingStart.revealed.empty());
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("initial-archive");
  aRealArchiveOpensItsBrowser(folder.path());
  anArchiveLikeFileNeedsItsTypeListed(folder.path());
  otherFilesAndFoldersDoNot(folder.path());
  theNameDecides(folder.path());
  aFileOpensItsFolderWithTheFileRevealed(folder.path());
  anArchiveOpensItsFolderAndIsBrowsed(folder.path());
  aPlainPathOpensAtOnce(folder.path());
  aFolderAndAMissingPathOpenAsTheyAre(folder.path());
  aContainerNameChangesNothingForFoldersAndMissingPaths(folder.path());
  std::println("initial archive checks passed");
  return 0;
}
