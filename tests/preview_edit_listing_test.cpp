#include "app/page/preview_edit_listing.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <optional>
#include <print>
#include <string_view>
#include <sys/stat.h>
#include <thread>

// What a listing says of an edited file: when it lists the saved file, which entry ids and identities count, and when
// the file itself is looked at to tell whether it changed on disk.
namespace {
  using luciole::DirectoryEntry;
  using luciole::EditedListing;
  using luciole::EntryPlace;
  using luciole::Location;
  using luciole::UserFileIdentity;
  using luciole::test::TempFolder;

  constexpr std::uint64_t kDevice = 7;
  constexpr std::uint64_t kOldInode = 11;
  constexpr std::uint64_t kSavedInode = 12;

  DirectoryEntry entry(std::uint64_t id, std::optional<std::uint64_t> inode) {
    DirectoryEntry listed;
    listed.id = id;
    listed.place = EntryPlace(Location::fromPath("/notes/a.txt"));
    listed.name = "a.txt";
    if (inode) {
      listed.tags.identity = true;
      listed.tags.device = kDevice;
      listed.tags.inode = *inode;
    }
    return listed;
  }

  UserFileIdentity saved(std::uint64_t inode) { return {.device = kDevice, .inode = inode}; }

  // Another listing counts its entries from the start, so it gives the saved file the id the old one had: only the
  // identity says it is the saved file.
  void theSavedIdentityIsListedUnderTheSameId() {
    EditedListing listing(entry(5, kOldInode), [] {});
    const auto revision = saved(kOldInode);
    listing.saveStarted();
    TEST_CHECK(!listing.see(entry(5, kOldInode), revision, true).relisted);
    listing.saved(saved(kSavedInode));
    TEST_CHECK(listing.awaited());
    TEST_CHECK(listing.see(entry(5, kSavedInode), saved(kSavedInode), false).relisted);
    TEST_CHECK(!listing.awaited());
    TEST_CHECK(!listing.see(entry(5, kSavedInode), saved(kSavedInode), false).relisted); // reported once
  }

  // Positive match: the listing did not know the old file's identity, and the saved file's is still told apart.
  void anOldEntryWithoutIdentityDoesNotHideTheSavedOne() {
    EditedListing listing(entry(5, std::nullopt), [] {});
    listing.saveStarted();
    listing.saved(saved(kSavedInode));
    TEST_CHECK(!listing.see(entry(5, std::nullopt), saved(kOldInode), false).relisted);
    TEST_CHECK(listing.see(entry(5, kSavedInode), saved(kSavedInode), false).relisted);
  }

  // A file replaced by someone else is not the saved file: the listing does not claim to list the saved one.
  void anotherReplacementIsNotTheSavedFile() {
    EditedListing listing(entry(5, kOldInode), [] {});
    listing.saveStarted();
    listing.saved(saved(kSavedInode));
    TEST_CHECK(!listing.see(entry(5, 99), saved(kSavedInode), false).relisted);
    TEST_CHECK(listing.awaited());
  }

  // An entry that has no identity, as one from a provider that gives none: only a new entry id says it was listed
  // anew.
  void entriesWithoutIdentityAreToldApartById() {
    EditedListing listing(entry(5, std::nullopt), [] {});
    listing.saveStarted();
    listing.saved(saved(kSavedInode));
    TEST_CHECK(!listing.see(entry(5, std::nullopt), saved(kSavedInode), false).relisted);
    TEST_CHECK(listing.awaited());
    TEST_CHECK(listing.see(entry(6, std::nullopt), saved(kSavedInode), false).relisted);
    TEST_CHECK(!listing.awaited());
  }

  // A new id counts whatever the identity says.
  void aNewIdIsAlwaysRelisted() {
    EditedListing listing(entry(5, kOldInode), [] {});
    TEST_CHECK(listing.see(entry(6, kOldInode), saved(kOldInode), false).relisted);
    TEST_CHECK(!listing.see(entry(6, kOldInode), saved(kOldInode), false).relisted);
  }

  // A refused save replaced nothing, and the next save starts from nothing.
  void aRefusedSaveForgetsTheSavedFile() {
    EditedListing listing(entry(5, kOldInode), [] {});
    listing.saveStarted();
    listing.saveRefused();
    TEST_CHECK(!listing.awaited());
    TEST_CHECK(!listing.see(entry(5, kSavedInode), saved(kOldInode), false).relisted);
    listing.saveStarted();
    listing.saved(saved(kSavedInode));
    TEST_CHECK(listing.see(entry(5, kSavedInode), saved(kSavedInode), false).relisted);
  }

  // The listing listed the new file before the save's callback: the wait is over, so the callback arms nothing and
  // the next refresh does not report the same file again.
  void aRelistBeforeTheSaveCallbackIsReportedOnce() {
    EditedListing listing(entry(5, kOldInode), [] {});
    listing.saveStarted();
    TEST_CHECK(listing.see(entry(6, kSavedInode), saved(kOldInode), true).relisted);
    TEST_CHECK(!listing.awaited());
    listing.saved(saved(kSavedInode));
    TEST_CHECK(!listing.awaited());
    TEST_CHECK(!listing.see(entry(6, kSavedInode), saved(kSavedInode), false).relisted);
    TEST_CHECK(listing.see(entry(7, kSavedInode), saved(kSavedInode), false).relisted); // a new entry still counts
  }
  constexpr std::int64_t kSecond = 1'700'000'000;

  // A file with listings of it. Its times are set by hand, so each revision and its order against a listing is known.
  struct OnDisk {
    TempFolder folder{"luciole-edited-listing-test"};
    std::filesystem::path path = folder.path() / "a.txt";
    int looks = 0; // looks at the file that ended

    static void write(const std::filesystem::path& to, std::string_view bytes, std::int64_t seconds, long nanoseconds) {
      TEST_CHECK((std::ofstream(to, std::ios::binary | std::ios::trunc) << bytes).good());
      const timespec times[2]{{.tv_sec = seconds, .tv_nsec = nanoseconds}, {.tv_sec = seconds, .tv_nsec = nanoseconds}};
      TEST_CHECK(::utimensat(AT_FDCWD, to.c_str(), times, 0) == 0);
    }
    void write(std::string_view bytes, std::int64_t seconds, long nanoseconds) const {
      write(path, bytes, seconds, nanoseconds);
    }
    // As a save does: another file takes the name.
    void replace(std::string_view bytes, std::int64_t seconds, long nanoseconds) const {
      const auto beside = folder.path() / "beside";
      write(beside, bytes, seconds, nanoseconds);
      std::filesystem::rename(beside, path);
    }

    UserFileIdentity revision() const {
      auto read = luciole::readUserFile(Location::fromPath(path.native()), 0, luciole::CancelToken{});
      TEST_CHECK(read.has_value());
      return read->identity;
    }
    // The entry a listing made now holds.
    DirectoryEntry listed() const {
      const auto now = revision();
      auto made = entry(5, now.inode);
      made.place = luciole::EntryPlace(Location::fromPath(path.native()));
      made.size = now.size;
      made.modifiedSeconds = static_cast<std::uint64_t>(now.modifiedSeconds);
      made.tags.device = now.device;
      made.tags.etag = true;
      made.tags.etagSeconds = static_cast<std::uint64_t>(now.modifiedSeconds);
      made.tags.etagNanoseconds = static_cast<std::uint32_t>(now.modifiedNanoseconds);
      return made;
    }

    std::function<void()> counts() {
      return [this] { ++looks; };
    }
    // Runs the main context until `count` looks ended in all.
    void untilLooks(int count) const {
      for (int round = 0; round < 10000 && looks < count; ++round) {
        turn();
      }
      TEST_CHECK(looks == count);
    }
    // Time enough for a look that should not be there.
    void rest() const {
      for (int round = 0; round < 50; ++round) {
        turn();
      }
    }
    static void turn() {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  };

  // Two saves before the listing catches up: it lists the first one when the second is on the disk. The file is the
  // one saved last, so it did not change, and one look settles it.
  void aLateListingOfAnEarlierSaveIsNoChange() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    disk.replace("Xone", kSecond, 2);
    const auto late = disk.listed();
    disk.replace("XoneY", kSecond, 3);
    const auto revision = disk.revision();
    TEST_CHECK(!listing.see(late, revision, false).changed);
    disk.untilLooks(1);
    TEST_CHECK(!listing.see(late, revision, false).changed);
    TEST_CHECK(!listing.see(disk.listed(), revision, false).changed);
    disk.rest();
    TEST_CHECK(!listing.see(disk.listed(), revision, false).changed && disk.looks == 1);
  }

  // The listing of the revision saved last, and facts not known yet, need no look at the file.
  void nothingIsReadWhenNothingLooksDifferent() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    TEST_CHECK(!listing.see(disk.listed(), disk.revision(), false).changed);
    disk.replace("two", kSecond, 2);
    TEST_CHECK(!listing.see(disk.listed(), disk.revision(), false).changed);
    auto plain = disk.listed(); // of a provider that gives neither identity nor nanoseconds
    plain.tags = {};
    TEST_CHECK(!listing.see(plain, disk.revision(), false).changed);
    plain.size.reset();
    TEST_CHECK(!listing.see(plain, disk.revision(), false).changed);
    disk.rest();
    TEST_CHECK(disk.looks == 0);
  }

  // Changes by another program, each listed after a save: another size, another second, only the nanoseconds, and a
  // replacement that keeps all of them; or a file gone by the time it is looked at. Each is told once.
  void aChangeByAnotherProgramIsTold() {
    struct Change {
      std::function<void(const OnDisk&)> make;
      bool plain = false; // the listing gives neither identity nor nanoseconds
    };
    const Change changes[]{
        {.make = [](const OnDisk& disk) { disk.write("other", kSecond, 2); }, .plain = true},
        {.make = [](const OnDisk& disk) { disk.write("owt", kSecond + 9, 2); }, .plain = true},
        {.make = [](const OnDisk& disk) { disk.write("owt", kSecond, 3); }},
        {.make = [](const OnDisk& disk) { disk.replace("owt", kSecond, 2); }},
    };
    for (const auto& change : changes) {
      for (const bool gone : {false, true}) {
        OnDisk disk;
        disk.write("one", kSecond, 1);
        EditedListing listing(disk.listed(), disk.counts());
        disk.replace("two", kSecond, 2);
        const auto revision = disk.revision();
        TEST_CHECK(!listing.see(disk.listed(), revision, false).changed);
        change.make(disk);
        auto now = disk.listed();
        if (change.plain) {
          now.tags = {};
        }
        if (gone) {
          std::filesystem::remove(disk.path);
        }
        TEST_CHECK(!listing.see(now, revision, false).changed); // the listing alone does not tell
        disk.untilLooks(1);
        TEST_CHECK(listing.see(now, revision, false).changed);
        TEST_CHECK(!listing.see(now, revision, false).changed);
        disk.rest();
        TEST_CHECK(disk.looks == 1);
      }
    }
  }

  // After a save another program puts the version before it back, by a rename, and the listing catches up with both at
  // once: the entry is a new one with the facts of the first. It is told, also when it is listed before the save ended.
  void theVersionBeforeTheSaveIsAChange() {
    for (const bool saving : {false, true}) {
      OnDisk disk;
      disk.write("one", kSecond, 1);
      const auto kept = disk.folder.path() / "kept";
      std::filesystem::create_hard_link(disk.path, kept);
      EditedListing listing(disk.listed(), disk.counts());
      const auto read = disk.revision();
      listing.saveStarted();
      disk.replace("two", kSecond, 2);
      const auto revision = disk.revision();
      std::filesystem::rename(kept, disk.path);
      auto back = disk.listed();
      back.id = 6;
      if (saving) {
        TEST_CHECK(listing.see(back, read, true).relisted);
      }
      listing.saved(revision);
      TEST_CHECK(listing.see(back, revision, false).relisted == !saving);
      disk.untilLooks(1);
      TEST_CHECK(listing.see(back, revision, false).changed);
    }
  }

  // A listing that follows its files is not watched: what a look for it found is told by see() and by nothing else.
  void anUnwatchedListingTellsThroughItself() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    const auto revision = disk.revision();
    disk.replace("other", kSecond, 2);
    const auto now = disk.listed();
    TEST_CHECK(!listing.see(now, revision, false).changed);
    disk.untilLooks(1);
    TEST_CHECK(!listing.changedOnDisk(revision, false));
    TEST_CHECK(listing.see(now, revision, false).changed);
  }

  // Other permissions make no other text.
  void otherPermissionsAreNoChange() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    disk.replace("Xone", kSecond, 2);
    const auto late = disk.listed();
    disk.replace("XoneY", kSecond, 3);
    const auto revision = disk.revision();
    std::this_thread::sleep_for(std::chrono::milliseconds(20)); // the clock of the change time moves
    TEST_CHECK(::chmod(disk.path.c_str(), 0600) == 0 && disk.revision() != revision);
    TEST_CHECK(!listing.see(late, revision, false).changed);
    disk.untilLooks(1);
    TEST_CHECK(!listing.see(late, revision, false).changed);
  }

  // A save during a look: what the look found is not told while the save runs, and says nothing of the revision the
  // save wrote. After a refused save it still counts.
  void aLookBeforeASaveSaysNothingOfTheSavedFile() {
    for (const bool refused : {false, true}) {
      OnDisk disk;
      disk.write("one", kSecond, 1);
      EditedListing listing(disk.listed(), disk.counts());
      const auto read = disk.revision();
      disk.write("other", kSecond, 2);
      const auto other = disk.listed();
      TEST_CHECK(!listing.see(other, read, false).changed);
      disk.untilLooks(1);
      TEST_CHECK(!listing.see(other, read, true).changed);
      if (refused) {
        TEST_CHECK(listing.see(other, read, false).changed);
        continue;
      }
      disk.replace("saved", kSecond, 3);
      TEST_CHECK(!listing.see(other, disk.revision(), false).changed);
      disk.untilLooks(2);
      TEST_CHECK(!listing.see(other, disk.revision(), false).changed);
    }
  }

  // The listing tells of another change during a look. A look that found the file changed is enough, however often a
  // file is written.
  void aChangeFoundIsToldAtOnce() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    const auto read = disk.revision();
    disk.write("other", kSecond, 2);
    TEST_CHECK(!listing.see(disk.listed(), read, false).changed);
    disk.write("another", kSecond, 3);
    TEST_CHECK(!listing.see(disk.listed(), read, false).changed);
    disk.untilLooks(1);
    TEST_CHECK(listing.see(disk.listed(), read, false).changed);
    disk.rest();
    TEST_CHECK(disk.looks == 1);
  }

  // The look ran before the change the listing tells of next, so the file is looked at again.
  void aChangeDuringALookIsTold() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    disk.replace("Xone", kSecond, 2);
    const auto late = disk.listed();
    disk.replace("XoneY", kSecond, 3);
    const auto revision = disk.revision();
    TEST_CHECK(!listing.see(late, revision, false).changed);
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // the look read the file; its end is not delivered
    disk.write("other", kSecond, 4);
    TEST_CHECK(!listing.see(disk.listed(), revision, false).changed);
    disk.untilLooks(1);
    TEST_CHECK(!listing.see(disk.listed(), revision, false).changed);
    disk.untilLooks(2);
    TEST_CHECK(listing.see(disk.listed(), revision, false).changed);
  }

  // Editing ends during a look: nobody is told.
  void aLookEndsWithTheListing() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    {
      EditedListing listing(disk.listed(), disk.counts());
      const auto read = disk.revision();
      disk.write("other", kSecond, 2);
      TEST_CHECK(!listing.see(disk.listed(), read, false).changed);
    }
    disk.rest();
    TEST_CHECK(disk.looks == 0);
  }
} // namespace

int main() {
  theSavedIdentityIsListedUnderTheSameId();
  anOldEntryWithoutIdentityDoesNotHideTheSavedOne();
  anotherReplacementIsNotTheSavedFile();
  entriesWithoutIdentityAreToldApartById();
  aNewIdIsAlwaysRelisted();
  aRefusedSaveForgetsTheSavedFile();
  aRelistBeforeTheSaveCallbackIsReportedOnce();
  aLateListingOfAnEarlierSaveIsNoChange();
  nothingIsReadWhenNothingLooksDifferent();
  aChangeByAnotherProgramIsTold();
  theVersionBeforeTheSaveIsAChange();
  otherPermissionsAreNoChange();
  anUnwatchedListingTellsThroughItself();
  aLookBeforeASaveSaysNothingOfTheSavedFile();
  aChangeFoundIsToldAtOnce();
  aChangeDuringALookIsTold();
  aLookEndsWithTheListing();
  std::println("preview-edit-listing: all checks passed");
  return 0;
}
