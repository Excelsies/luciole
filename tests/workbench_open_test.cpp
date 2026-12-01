#include "app/page/workbench_open.h"
#include "fs/recent_files.h"
#include "preview_edit_rig.h"

#include <filesystem>
#include <string>
#include <unistd.h>
#include <vector>

// Opening a file of the Workbench: one ZIP shows the archive browser, as Open does in the list, and is not launched;
// every other file is launched as before; the visit is recorded either way. Through the real session, with the
// page's listing and a column ahead as the places a file comes from.
namespace {
  using namespace luciole::test::edit;
  using luciole::ArchiveFacts;
  using luciole::Location;
  namespace fs = std::filesystem;

  constexpr std::string_view kEmptyZip{"PK\x05\x06\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 22};

  struct Folder {
    Files files;
    Folder() {
      files.write("pack.zip", kEmptyZip);
      files.write("note.txt", "hello\n");
      files.write("part.zip.002", "split");
      files.write("sub/inner.zip", kEmptyZip);
      files.write("late.zip", kEmptyZip);
      files.write("pack.tar", "tar bytes");
      files.write("tool.jar", kEmptyZip);
      files.write("phone.apk", kEmptyZip);
      files.write("secret.zip", kEmptyZip, 0000);
      fs::create_symlink("pack.zip", files.folder / "link.zip");
    }
    Location at(const std::string& relative) const { return Location::fromPath((files.folder / relative).native()); }
  };

  struct Opened {
    std::vector<std::string> visited;
    std::vector<std::string> launched;
    std::vector<std::string> browsed;
    std::vector<std::string> used; // the files and types the recent list was told of
    bool refuse = false;           // the archive browser is refused, as while a file job runs
    luciole::ArchiveContainerSet openAsArchive;
    bool browseArchives = true;

    luciole::WorkbenchOpenHooks hooks() {
      return {
          .visited = [this](const Location& file) { visited.push_back(*file.basename()); },
          .launch = [this](const Location& file) { launched.push_back(*file.basename()); },
          .used =
              [this](const Location& file, const std::string& type) { used.push_back(*file.basename() + " " + type); },
          .browseArchive =
              [this](const ArchiveFacts& archive) {
                browsed.push_back(*archive.location.basename());
                return !refuse;
              },
          .openAsArchive = openAsArchive,
          .browseArchives = browseArchives
      };
    }
  };

  std::vector<const luciole::DirectoryModel*> modelsOf(Rig& rig) {
    std::vector<const luciole::DirectoryModel*> models{&rig.browser.model()};
    for (std::size_t column = 0; column < rig.session->lookahead().count(); ++column) {
      models.push_back(&rig.session->lookahead().model(column));
    }
    return models;
  }

  void open(Rig& rig, const Folder& folder, const std::string& name, bool chooser, Opened& opened) {
    luciole::openWorkbenchFile(folder.at(name), modelsOf(rig), chooser, opened.hooks());
  }

  void aZipShowsTheArchiveBrowser(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "pack.zip", false, opened);
    TEST_CHECK(opened.browsed == std::vector<std::string>{"pack.zip"} && opened.launched.empty());
    TEST_CHECK(opened.visited == std::vector<std::string>{"pack.zip"});
  }

  void otherFilesAreLaunched(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "note.txt", false, opened);
    open(rig, folder, "part.zip.002", false, opened); // a later part of a split archive is no archive here
    open(rig, folder, "pack.zip", true, opened);      // a file chooser launches nothing but also browses nothing
    TEST_CHECK(opened.launched == (std::vector<std::string>{"note.txt", "part.zip.002", "pack.zip"}));
    TEST_CHECK(opened.browsed.empty());
    TEST_CHECK(opened.visited == opened.launched);
  }

  void aColumnAheadAndAShapeOpenTheSameWay(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    rig.session->lookahead().follow({.target = luciole::WorkbenchEntry{.location = folder.at("sub"), .folder = true}});
    rig.frames([&] {
      return rig.session->lookahead().count() == 1
          && rig.session->lookahead().model(0).snapshot().status == luciole::DirectoryStatus::Ready;
    });
    Opened opened;
    open(rig, folder, "sub/inner.zip", false, opened); // a row of the column ahead
    open(rig, folder, "late.zip", false, opened);      // a file no listing holds, as a piece of the instrument is
    TEST_CHECK((opened.browsed == std::vector<std::string>{"inner.zip", "late.zip"}) && opened.launched.empty());
    TEST_CHECK(opened.visited.size() == 2);
  }

  void aTarBrowsesAndOddFilesAreLaunched(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "pack.tar", false, opened);
    TEST_CHECK(opened.browsed == std::vector<std::string>{"pack.tar"} && opened.launched.empty());
    open(rig, folder, "link.zip", false, opened); // a link to a ZIP is the link's business, as in the list
    TEST_CHECK(opened.launched == std::vector<std::string>{"link.zip"});
    luciole::openWorkbenchFile(
        Location::fromUri("sftp://example.invalid/pack.zip"), modelsOf(rig), false, opened.hooks()
    );
    TEST_CHECK(opened.launched.back() == "pack.zip" && opened.browsed.size() == 1); // not a native file
    if (::geteuid() == 0) {
      std::println("skipped the unreadable ZIP: running as root reads everything");
    } else {
      open(rig, folder, "secret.zip", false, opened);
      TEST_CHECK(opened.launched.back() == "secret.zip" && opened.browsed.size() == 1);
    }
  }

  // An archive container goes to its program unless its type is switched on; the others are untouched.
  void aContainerFollowsItsSetting(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "tool.jar", false, opened);
    TEST_CHECK(opened.launched == std::vector<std::string>{"tool.jar"} && opened.browsed.empty());
    opened.openAsArchive.set(*luciole::archiveContainerByName("jar"));
    open(rig, folder, "tool.jar", false, opened);
    open(rig, folder, "phone.apk", false, opened); // another type stays with its program
    open(rig, folder, "pack.zip", false, opened);
    TEST_CHECK(opened.browsed == (std::vector<std::string>{"tool.jar", "pack.zip"}));
    TEST_CHECK(opened.launched == (std::vector<std::string>{"tool.jar", "phone.apk"}));
    open(rig, folder, "tool.jar", true, opened); // a file chooser browses nothing
    TEST_CHECK(opened.browsed.size() == 2 && opened.launched.size() == 3);
    // The menu and the refusal still take every container.
    const auto facts = luciole::archiveFactsFor(folder.at("phone.apk"), {});
    TEST_CHECK(luciole::ActionRegistry::browsableFile(facts));
    TEST_CHECK(luciole::ActionRegistry::browseArchiveState(false, facts).enabled);
  }

  // With Browse Archives off every archive is launched, a switched-on container and a plain archive alike; the menu
  // still offers the browser.
  void browseArchivesOffLaunchesEveryArchive(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    opened.openAsArchive.set(*luciole::archiveContainerByName("jar"));
    opened.browseArchives = false;
    for (const char* name : {"pack.zip", "pack.tar", "tool.jar"}) {
      open(rig, folder, name, false, opened);
    }
    TEST_CHECK(opened.browsed.empty());
    TEST_CHECK(opened.launched == (std::vector<std::string>{"pack.zip", "pack.tar", "tool.jar"}));
    TEST_CHECK(opened.visited == opened.launched);
    const auto facts = luciole::archiveFactsFor(folder.at("pack.zip"), {});
    TEST_CHECK(luciole::ActionRegistry::browseArchiveState(false, facts).enabled);
  }

  // A launched file is used: the shared recent list is told of a regular file, never of a link, a browsed archive or a
  // file that is not there, and the list a real RecentFiles writes holds it.
  void aLaunchedFileIsUsed(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "note.txt", false, opened);
    open(rig, folder, "tool.jar", false, opened);
    open(rig, folder, "link.zip", false, opened);
    open(rig, folder, "gone.zip", false, opened);
    open(rig, folder, "pack.zip", false, opened); // browsed, not launched
    TEST_CHECK(opened.launched == (std::vector<std::string>{"note.txt", "tool.jar", "link.zip", "gone.zip"}));
    TEST_CHECK(opened.used.size() == 2 && opened.used[0] == "note.txt text/plain");
    TEST_CHECK(opened.used[1].starts_with("tool.jar ") && opened.used[1].size() > std::string_view("tool.jar ").size());
    const auto list = folder.files.temp.path() / "recently-used.xbel";
    luciole::RecentFiles recent(list);
    luciole::WorkbenchOpenHooks hooks = opened.hooks();
    hooks.used = [&](const Location& file, const std::string& type) { recent.recordUse(file, type); };
    luciole::openWorkbenchFile(folder.at("note.txt"), modelsOf(rig), false, hooks);
    rig.until([&] { return !recent.busy(); });
    TEST_CHECK(fs::exists(list));
    const std::unique_ptr<GBookmarkFile, decltype(&g_bookmark_file_free)> bookmarks(
        g_bookmark_file_new(), g_bookmark_file_free
    );
    TEST_CHECK(g_bookmark_file_load_from_file(bookmarks.get(), list.c_str(), nullptr));
    TEST_CHECK(g_bookmark_file_has_item(bookmarks.get(), folder.at("note.txt").uri().c_str()));
    TEST_CHECK(g_bookmark_file_get_size(bookmarks.get()) == 1);
  }

  // A refused or failed archive browser records no visit; a launch does.
  void aRefusedOpenIsNoVisit(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    opened.refuse = true;
    open(rig, folder, "pack.zip", false, opened);
    TEST_CHECK(opened.browsed.size() == 1 && opened.launched.empty() && opened.visited.empty());
    open(rig, folder, "note.txt", false, opened);
    TEST_CHECK(opened.visited == std::vector<std::string>{"note.txt"});
  }

  void aMissingFileIsLaunched(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.files.folder);
    Opened opened;
    open(rig, folder, "gone.zip", false, opened);
    TEST_CHECK(opened.launched == std::vector<std::string>{"gone.zip"} && opened.browsed.empty());
  }

  // The refusal is the one Browse Archive gives for a row.
  void runningJobsRefuseTheBrowser() {
    const Folder folder;
    const auto facts = luciole::archiveFactsFor(folder.at("pack.zip"), {});
    TEST_CHECK(luciole::ActionRegistry::browsableFile(facts));
    const auto busy = luciole::ActionRegistry::browseArchiveState(true, facts);
    TEST_CHECK(!busy.enabled && busy.reasonKey == "browser.action-registry.another-file-operation-is-still-finishing");
    TEST_CHECK(luciole::ActionRegistry::browseArchiveState(false, facts).enabled);
    const auto text = luciole::archiveFactsFor(folder.at("note.txt"), {});
    TEST_CHECK(
        luciole::ActionRegistry::browseArchiveState(false, text).reasonKey == "workbench.actions.select-one-archive"
    );
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  aZipShowsTheArchiveBrowser(*capture);
  otherFilesAreLaunched(*capture);
  aColumnAheadAndAShapeOpenTheSameWay(*capture);
  aTarBrowsesAndOddFilesAreLaunched(*capture);
  aContainerFollowsItsSetting(*capture);
  browseArchivesOffLaunchesEveryArchive(*capture);
  aLaunchedFileIsUsed(*capture);
  aRefusedOpenIsNoVisit(*capture);
  aMissingFileIsLaunched(*capture);
  runningJobsRefuseTheBrowser();
  std::println("workbench-open: all checks passed");
  return 0;
}
