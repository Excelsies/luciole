#include "app/page/initial_archive.h"
#include "fs/archive_container.h"
#include "fs/location.h"
#include "table_fixture.h"
#include "temp_folder.h"
#include "test_check.h"

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <print>
#include <string>
#include <string_view>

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
} // namespace

int main() {
  const luciole::test::TempFolder folder("initial-archive");
  aRealArchiveOpensItsBrowser(folder.path());
  anArchiveLikeFileNeedsItsTypeListed(folder.path());
  otherFilesAndFoldersDoNot(folder.path());
  theNameDecides(folder.path());
  std::println("initial archive checks passed");
  return 0;
}
