#include "app/page/initial_archive.h"
#include "browser/browser_controller.h"
#include "config/settings.h"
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
#include <sys/stat.h>
#include <vector>

// A file handed to the page at start: the two launch settings decide whether its contents are checked and whether it
// follows Browse Archives and Open as Archive and shows its folder. Every file is a real one.
namespace {
  using luciole::ArchiveContainerSet;
  using luciole::BrowserSettings;
  using luciole::DirectoryStatus;
  using luciole::Location;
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
  fs::path archiveFile(const fs::path& folder, const std::string& name) {
    const auto path = folder / name;
    luciole::test::table::writeZip(path, {{"inside.txt", "text"}});
    return path;
  }

  fs::path plainFile(const fs::path& folder, const std::string& name) {
    const auto path = folder / name;
    std::ofstream(path) << "text";
    return path;
  }

  BrowserSettings launchSettings(bool checkContents, bool showInFolder) {
    BrowserSettings settings;
    settings.launchCheckContents = checkContents;
    settings.launchShowInFolder = showInFolder;
    return settings;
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
    void open(const fs::path& path, const BrowserSettings& settings) {
      browser.openLaunchLocation(
          Location::fromPath(path.native()), [this](const Location& file) { browsed.push_back(file); },
          luciole::launchRules(settings, [this](const Location& file) { revealed.push_back(file); })
      );
    }

    // Waits until the browser lists `folder`, or reports that it cannot.
    void listed(const fs::path& folder, DirectoryStatus status) {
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

  // The file's folder opens and the file is handed to the archive browser.
  void expectBrowsed(const fs::path& file, const BrowserSettings& settings) {
    Start start;
    start.open(file, settings);
    start.listed(file.parent_path(), DirectoryStatus::Ready);
    pumpUntil(start.source, [&] { return !start.browsed.empty(); });
    start.settle();
    TEST_CHECK(start.browsed == std::vector{Location::fromPath(file.native())} && start.revealed.empty());
  }

  // The file's folder opens and the file is handed on to be selected.
  void expectRevealed(const fs::path& file, const BrowserSettings& settings) {
    Start start;
    start.open(file, settings);
    start.listed(file.parent_path(), DirectoryStatus::Ready);
    pumpUntil(start.source, [&] { return !start.revealed.empty(); });
    start.settle();
    TEST_CHECK(start.revealed == std::vector{Location::fromPath(file.native())} && start.browsed.empty());
  }

  // The path opens as the location itself, with the status the folder load reports for it; nothing is handed on.
  void expectAsGiven(const fs::path& path, const BrowserSettings& settings, DirectoryStatus status) {
    Start start;
    start.open(path, settings);
    start.listed(path, status);
    start.settle();
    TEST_CHECK(start.browsed.empty() && start.revealed.empty());
  }

  // The path is the browser's location as soon as the call returns, with no turn of the main loop.
  void expectAtOnce(const fs::path& path, const BrowserSettings& settings) {
    Start start;
    start.open(path, settings);
    TEST_CHECK(start.browser.model().snapshot().location == Location::fromPath(path.native()));
    start.settle();
    TEST_CHECK(start.browsed.empty() && start.revealed.empty());
  }

  // A ZIP without an archive name browses when contents are checked, whatever the second setting says, and opens as
  // given when only names count.
  void contentsFindAnArchiveWithoutItsName(const fs::path& folder) {
    const auto file = archiveFile(folder, "package.xdc");
    for (const bool showInFolder : {true, false}) {
      expectBrowsed(file, launchSettings(true, showInFolder));
      expectAsGiven(file, launchSettings(false, showInFolder), DirectoryStatus::Error);
    }
  }

  // With the second setting on, Browse Archives off shows a real archive's folder with the file selected; off, the
  // archive browses as found.
  void browseArchivesOffNeedsTheSecondSetting(const fs::path& folder) {
    const auto zip = archiveFile(folder, "data.zip");
    for (const bool checkContents : {true, false}) {
      auto settings = launchSettings(checkContents, true);
      settings.browseArchives = false;
      expectRevealed(zip, settings);
      settings.launchShowInFolder = false;
      expectBrowsed(zip, settings);
    }
  }

  // An archive-like file browses with its type listed and is revealed without it; with the second setting off the
  // list is not read, so an unlisted file is never revealed.
  void anArchiveLikeFileFollowsItsListing(const fs::path& folder) {
    const auto jar = archiveFile(folder, "app.jar");
    for (const bool checkContents : {true, false}) {
      auto settings = launchSettings(checkContents, true);
      settings.openAsArchive = listing({"jar"});
      expectBrowsed(jar, settings);
      settings.openAsArchive = {};
      expectRevealed(jar, settings);
    }
    // Off, the system's own type decides: browsed when it calls the file a plain archive, opened as given when not.
    auto off = launchSettings(true, false);
    off.openAsArchive = {};
    Start start;
    start.open(jar, off);
    pumpUntil(start.source, [&] {
      const auto& snapshot = start.browser.model().snapshot();
      return (snapshot.location == Location::fromPath(folder.native()) && snapshot.status == DirectoryStatus::Ready)
          || (snapshot.location == Location::fromPath(jar.native()) && snapshot.status == DirectoryStatus::Error);
    });
    start.settle();
    TEST_CHECK(start.revealed.empty());
  }

  // A plain file opens its folder with the file selected when contents are checked; off, or with the second setting
  // off, it opens as given, with no wait when only names count.
  void aPlainFileIsRevealedOrOpenedAsGiven(const fs::path& folder) {
    const auto file = plainFile(folder, "notes.txt");
    expectRevealed(file, launchSettings(true, true));
    expectAsGiven(file, launchSettings(true, false), DirectoryStatus::Error);
    expectAtOnce(file, launchSettings(false, true));
    expectAtOnce(file, launchSettings(false, false));
  }

  // A named pipe is a file that is not a folder: with the second setting on it shows its folder with the pipe
  // selected, named like an archive or not (checked contents) or named like one (names only); off, it opens as given.
  // The pipe is never opened for reading.
  void aSpecialFileFollowsTheSecondSetting(const fs::path& folder) {
    const auto pipe = folder / "queue";
    const auto namedPipe = folder / "queue.zip";
    TEST_CHECK(::mkfifo(pipe.c_str(), 0600) == 0);
    TEST_CHECK(::mkfifo(namedPipe.c_str(), 0600) == 0);
    expectRevealed(pipe, launchSettings(true, true));
    expectRevealed(namedPipe, launchSettings(true, true));
    expectRevealed(namedPipe, launchSettings(false, true));
    expectAsGiven(pipe, launchSettings(true, false), DirectoryStatus::Error);
    expectAsGiven(namedPipe, launchSettings(true, false), DirectoryStatus::Error);
    expectAsGiven(namedPipe, launchSettings(false, false), DirectoryStatus::Error);
  }

  // A folder, whatever its name, and a missing path open as they are under every combination.
  void foldersAndMissingPathsChangeNothing(const fs::path& folder) {
    fs::create_directories(folder / "plain-folder");
    fs::create_directories(folder / "folder.zip");
    fs::create_directories(folder / "dir.jar");
    TEST_CHECK(!fs::exists(folder / "missing.zip"));
    for (const bool checkContents : {true, false}) {
      for (const bool showInFolder : {true, false}) {
        const auto settings = launchSettings(checkContents, showInFolder);
        for (const auto* name : {"plain-folder", "folder.zip", "dir.jar"}) {
          expectAsGiven(folder / name, settings, DirectoryStatus::Ready);
        }
        expectAsGiven(folder / "missing.zip", settings, DirectoryStatus::Error);
      }
    }
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("initial-archive");
  contentsFindAnArchiveWithoutItsName(folder.path());
  browseArchivesOffNeedsTheSecondSetting(folder.path());
  anArchiveLikeFileFollowsItsListing(folder.path());
  aPlainFileIsRevealedOrOpenedAsGiven(folder.path());
  aSpecialFileFollowsTheSecondSetting(folder.path());
  foldersAndMissingPathsChangeNothing(folder.path());
  std::println("initial archive checks passed");
  return 0;
}
