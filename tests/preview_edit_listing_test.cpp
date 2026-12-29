#include "app/page/preview_edit_listing.h"
#include "fs/background_job.h"
#include "temp_folder.h"
#include "test_check.h"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib-unix.h>
#include <glib.h>
#include <iterator>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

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

  // Without a watch, as where none can start, what a look for the listing found is told by see() and by nothing else.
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

  // Frames until the watch tells of a change, or for a while when it is to tell of none. A look reads the file on a
  // worker, which each frame waits for, so that a slow look ends within these frames too.
  bool watchTells(EditedListing& listing, const UserFileIdentity& revision, bool expected) {
    for (int round = 0; round < (expected ? 2000 : 200); ++round) {
      luciole::waitForBackgroundJobs();
      OnDisk::turn();
      if (listing.changedOnDisk(revision, false)) {
        return true;
      }
    }
    return false;
  }

  // Runs the main context until the watch named the file or a look ended.
  void untilHeard(const OnDisk& disk, int before) {
    for (int round = 0; round < 10000 && disk.looks == before; ++round) {
      OnDisk::turn();
    }
    TEST_CHECK(disk.looks > before);
  }

  // A file that comes back and goes again before what the look at it found is taken: the second time is told too,
  // whether that look is still on its way or has ended.
  void aChangeGoneAgainDuringTheLookIsTold() {
    for (const bool ended : {false, true}) {
      std::println("the look ended: {}", ended);
      OnDisk disk;
      disk.write("one", kSecond, 1);
      EditedListing listing(disk.listed(), disk.counts());
      listing.watch(disk.path);
      const auto revision = disk.revision();
      const auto away = disk.folder.path() / "away";
      std::filesystem::rename(disk.path, away);
      TEST_CHECK(watchTells(listing, revision, true));
      int heard = disk.looks;
      std::filesystem::rename(away, disk.path);
      untilHeard(disk, heard);
      heard = disk.looks;
      TEST_CHECK(!listing.changedOnDisk(revision, false)); // the look begins
      if (ended) {
        untilHeard(disk, heard); // nothing else moved, so this is its end
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(200)); // it read the file; its end is not delivered
      }
      std::filesystem::rename(disk.path, away);
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      TEST_CHECK(watchTells(listing, revision, true));
    }
  }

  // A file gone, saved anew and gone again is told each time, and so is one moved away, back and away.
  void aChangeThatComesBackIsToldAgain() {
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    listing.watch(disk.path);
    auto revision = disk.revision();
    TEST_CHECK(std::filesystem::remove(disk.path));
    TEST_CHECK(watchTells(listing, revision, true));
    listing.saveStarted();
    disk.replace("two", kSecond, 2);
    revision = disk.revision();
    listing.saved(revision);
    TEST_CHECK(!watchTells(listing, revision, false));
    TEST_CHECK(std::filesystem::remove(disk.path));
    TEST_CHECK(watchTells(listing, revision, true));

    int heard = disk.looks;
    disk.write("three", kSecond, 3);
    revision = disk.revision();
    untilHeard(disk, heard); // a file that went and is there again is named some time later on a loaded machine
    TEST_CHECK(!watchTells(listing, revision, false));
    const auto away = disk.folder.path() / "away";
    for (int time = 0; time < 2; ++time) {
      std::filesystem::rename(disk.path, away);
      TEST_CHECK(watchTells(listing, revision, true));
      heard = disk.looks;
      std::filesystem::rename(away, disk.path);
      untilHeard(disk, heard);
      TEST_CHECK(!watchTells(listing, revision, false));
    }
  }

  // The folder of the watched file moved or renamed takes the file from its place.
  void aMovedFolderIsTold() {
    OnDisk disk;
    const auto folder = disk.folder.path() / "sub";
    TEST_CHECK(std::filesystem::create_directory(folder));
    disk.path = folder / "a.txt";
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    listing.watch(disk.path);
    const auto revision = disk.revision();
    TEST_CHECK(!watchTells(listing, revision, false));
    // Away, back and away: each move is told. GLib looks for a folder that went every four seconds, so the watch is
    // back some time after the folder is, and then has the file looked at.
    const auto moved = disk.folder.path() / "moved";
    std::filesystem::rename(folder, moved);
    TEST_CHECK(watchTells(listing, revision, true));
    const int looked = disk.looks;
    std::filesystem::rename(moved, folder);
    for (int round = 0; round < 15000 && disk.looks == looked; ++round) {
      OnDisk::turn();
      TEST_CHECK(!listing.changedOnDisk(revision, false));
    }
    // The move back may count more than once, so a count does not say that its look ended: watchTells sees to that.
    TEST_CHECK(disk.looks > looked && !watchTells(listing, revision, false));
    std::filesystem::rename(folder, moved);
    TEST_CHECK(watchTells(listing, revision, true));
  }

  // Where no folder can be watched, as when no more monitors are to be had, one line in the log says so. It takes a
  // process of its own: its first monitor fails for want of a descriptor, and so does every later one. GLib's worker
  // thread, which a monitor needs too and cannot do without, is started before.
  void aWatchThatCannotStartIsLogged() {
    g_source_remove(g_unix_signal_add(SIGWINCH, [](gpointer) -> gboolean { return G_SOURCE_REMOVE; }, nullptr));
    OnDisk disk;
    disk.write("one", kSecond, 1);
    EditedListing listing(disk.listed(), disk.counts());
    const auto log = disk.folder.path() / "log";
    const int kept = ::dup(STDERR_FILENO);
    const int into = ::open(log.c_str(), O_WRONLY | O_CREAT, 0600);
    TEST_CHECK(kept >= 0 && into >= 0 && ::dup2(into, STDERR_FILENO) >= 0 && ::close(into) == 0);
    rlimit before{};
    TEST_CHECK(::getrlimit(RLIMIT_NOFILE, &before) == 0);
    const int next = ::dup(kept); // the lowest free descriptor
    TEST_CHECK(next >= 0 && ::close(next) == 0);
    const rlimit none{.rlim_cur = static_cast<rlim_t>(next), .rlim_max = before.rlim_max};
    TEST_CHECK(::setrlimit(RLIMIT_NOFILE, &none) == 0);
    listing.watch(disk.path);
    TEST_CHECK(::setrlimit(RLIMIT_NOFILE, &before) == 0);
    TEST_CHECK(::dup2(kept, STDERR_FILENO) >= 0 && ::close(kept) == 0);
    std::ifstream input(log);
    const std::string said{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    std::print("{}", said);
    TEST_CHECK(said.contains("cannot watch") && said.contains(disk.folder.path().string()));
  }

  // Runs `check` in a child, before this process has threads of its own.
  void inAProcessOfItsOwn(void (*check)()) {
    const pid_t child = ::fork();
    TEST_CHECK(child >= 0);
    if (child == 0) {
      check();
      std::exit(0);
    }
    int status = 0;
    TEST_CHECK(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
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
  inAProcessOfItsOwn(aWatchThatCannotStartIsLogged); // first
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
  aChangeThatComesBackIsToldAgain();
  aChangeGoneAgainDuringTheLookIsTold();
  aMovedFolderIsTold();
  std::println("preview-edit-listing: all checks passed");
  return 0;
}
