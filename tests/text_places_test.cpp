#include "config/text_places.h"
#include "fs/background_job.h"
#include "test_check.h"
#include "visit_fixture.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <glib.h>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  using luciole::Location;
  using luciole::TextPlace;
  using luciole::TextPlaceEntry;
  using luciole::TextPlaceService;
  using luciole::TextPlaceStore;
  using test::readFile;
  using test::writeFile;

  struct Fixture {
    luciole::test::TempFolder folder{"luciole-text-places-test"};
    fs::path file = folder.path() / "state/text_places.toml";
  };

  void until(const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      if (g_main_context_iteration(nullptr, FALSE) == FALSE) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }

  std::string uri(int number) { return std::format("file:///home/user/{}.txt", number); }

  void storesPlaces() {
    const Fixture fixture;
    TextPlaceStore store(fixture.file);
    store.load();
    TEST_CHECK(store.entries().empty() && store.issues().empty());
    std::vector<TextPlaceEntry> entries;
    entries.reserve(206);
    for (int i = 0; i < 205; ++i) {
      entries.push_back({.uri = uri(i), .place = {.line = static_cast<std::uint32_t>(i), .column = 4'294'967'294U}});
    }
    entries.push_back({.uri = "https://user:secret@example.org/a", .place = {.line = 1, .column = 1}});
    TEST_CHECK(store.save(entries) != luciole::AtomicWriteState::NotCommitted);
    TextPlaceStore again(fixture.file);
    again.load();
    TEST_CHECK(again.issues().empty() && again.entries().size() == TextPlaceStore::limit);
    TEST_CHECK(again.entries() == std::vector(entries.begin() + 5, entries.begin() + 205));
    TEST_CHECK(!readFile(fixture.file).contains("secret"));
    TEST_CHECK((fs::status(fixture.file).permissions() & fs::perms(077)) == fs::perms::none);
    // Paths too long for the file: the last ones stay.
    for (auto& entry : entries) {
      entry.uri = std::format("file:///{}{}", std::string(3000, 'a'), entry.place.line);
    }
    entries.pop_back();
    TEST_CHECK(store.save(entries) != luciole::AtomicWriteState::NotCommitted && store.issues().empty());
    TEST_CHECK(fs::file_size(fixture.file) <= TextPlaceStore::maxBytes && store.entries().back() == entries.back());
    TEST_CHECK(store.entries().size() > 50 && store.entries().size() < 100);
  }

  void skipsWhatIsWrong() {
    const Fixture fixture;
    writeFile(
        fixture.file,
        "schema_version = 1\n"
        "[[files]]\nuri = \"file:///a\"\nline = 0\ncolumn = 1\n"
        "[[files]]\nuri = \"file:///b\"\nline = 1\ncolumn = 4294967296\n"
        "[[files]]\nuri = \"file:///c\"\nline = \"1\"\ncolumn = 1\n"
        "[[files]]\nuri = \"nothing\"\nline = 1\ncolumn = 1\n"
        "[[files]]\nuri = \"file:///d\"\nline = 1\ncolumn = 1\n"
        "[[files]]\nuri = \"file:///d\"\nline = 7\ncolumn = 3\n"
    );
    TextPlaceStore store(fixture.file);
    store.load();
    TEST_CHECK(store.issues().size() == 4);
    TEST_CHECK((store.entries() == std::vector{TextPlaceEntry{.uri = "file:///d", .place = {.line = 6, .column = 2}}}));
    for (const auto* text : {"not toml [", "schema_version = 99\n", "files = []\n"}) {
      writeFile(fixture.file, text);
      store.load();
      TEST_CHECK(!store.issues().empty() && store.entries().empty());
    }
  }

  void keepsPlaces() {
    const Fixture fixture;
    const auto a = Location::fromUri(uri(1));
    const auto b = Location::fromUri(uri(2));
    const auto rest = [](const TextPlaceService& service) { until([&] { return !service.busy(); }); };
    {
      TextPlaceService service(fixture.file);
      service.leave(a, {.line = 3, .column = 4}); // off
      TEST_CHECK(!service.busy());
      service.setEnabled(true);
      service.leave(a, {.line = 5, .column = 6}); // before the places are read
      TEST_CHECK(service.busy() && !service.lookup(a));
      rest(service);
      TEST_CHECK((service.lookup(a) == TextPlace{.line = 5, .column = 6}) && !service.lookup(b));
      const auto written = fs::last_write_time(fixture.file);
      const auto text = readFile(fixture.file);
      service.leave(a, {.line = 5, .column = 6}); // nothing new
      service.leave(b, {});
      TEST_CHECK(!service.busy() && fs::last_write_time(fixture.file) == written && readFile(fixture.file) == text);
      service.leave(b, {.line = 1, .column = 0});
    } // written after it went
    luciole::waitForBackgroundJobs();
    TextPlaceService service(fixture.file);
    service.setEnabled(true);
    rest(service);
    TEST_CHECK((service.lookup(b) == TextPlace{.line = 1, .column = 0}) && service.lookup(a));
    service.leave(a, {}); // at its start is as unknown
    rest(service);
    TEST_CHECK(!service.lookup(a) && !readFile(fixture.file).contains(a.uri()));
    service.setEnabled(false);
    TEST_CHECK(!service.lookup(b));
    service.leave(b, {.line = 9, .column = 9});
    service.setEnabled(true);
    TEST_CHECK((service.lookup(b) == TextPlace{.line = 1, .column = 0}));
    // The one left longest ago goes.
    service.leave(a, {.line = 1, .column = 1});
    for (int i = 10; i < 10 + static_cast<int>(TextPlaceStore::limit) - 2; ++i) {
      service.leave(Location::fromUri(uri(i)), {.line = 1, .column = 1});
    }
    service.leave(b, {.line = 2, .column = 2});
    TEST_CHECK(service.lookup(a) && service.lookup(b));
    service.leave(Location::fromUri(uri(5)), {.line = 1, .column = 1});
    TEST_CHECK(!service.lookup(a) && service.lookup(b));
    rest(service);
    TEST_CHECK(service.error().empty());
  }

  // Everything is forgotten, on or off, read or not, and what is left later is kept again.
  void forgetsPlaces() {
    const auto a = Location::fromUri(uri(1));
    const auto b = Location::fromUri(uri(2));
    for (const bool enabled : {true, false}) {
      for (const bool read : {true, false}) {
        const Fixture fixture;
        {
          TextPlaceStore store(fixture.file);
          TEST_CHECK(
              store.save({{.uri = a.uri(), .place = {.line = 1, .column = 1}}})
              != luciole::AtomicWriteState::NotCommitted
          );
        }
        TextPlaceService service(fixture.file);
        service.setEnabled(enabled);
        if (read) {
          until([&] { return !service.busy(); });
        }
        TEST_CHECK(service.lookup(a).has_value() == (enabled && read));
        service.leave(b, {.line = 2, .column = 2}); // and what is being written, waits for that or for the read
        service.leave(b, {.line = 2, .column = 3});
        int cleared = 0;
        const auto ended = [&] {
          TEST_CHECK(service.error().empty() && !fs::exists(fixture.file));
          ++cleared;
        };
        service.clear(ended);
        TEST_CHECK(service.busy() && cleared == 0 && !service.lookup(a) && !service.lookup(b));
        service.clear(ended); // both hear
        until([&] { return !service.busy(); });
        TEST_CHECK(cleared == 2 && !service.lookup(a) && !service.lookup(b) && !fs::exists(fixture.file));
        service.setEnabled(true);
        until([&] { return !service.busy(); });
        service.leave(b, {.line = 3, .column = 3});
        until([&] { return !service.busy(); });
        TEST_CHECK(cleared == 2 && service.lookup(b) && !service.lookup(a));
        TEST_CHECK(readFile(fixture.file).contains(b.uri()) && !readFile(fixture.file).contains(a.uri()));
        // Left while the clear runs, it is kept.
        service.clear([&] { ++cleared; });
        service.leave(a, {.line = 4, .column = 4});
        until([&] { return !service.busy(); });
        TEST_CHECK(cleared == 3 && service.lookup(a) && !service.lookup(b));
        TEST_CHECK(readFile(fixture.file).contains(a.uri()) && !readFile(fixture.file).contains(b.uri()));
      }
    }
    // What cannot be removed is told.
    const Fixture fixture;
    fs::create_directories(fixture.file / "in the way");
    TextPlaceService service(fixture.file);
    std::string error;
    service.clear([&] { error = service.error(); });
    until([&] { return !service.busy(); });
    TEST_CHECK(!error.empty());
  }

  // A file that cannot be read is told and counts as empty, and what is left meanwhile and later is kept.
  void startsEmptyWhenItCannotRead() {
    const Fixture fixture;
    writeFile(fixture.file, "not toml [");
    TextPlaceService service(fixture.file);
    service.setEnabled(true);
    const auto a = Location::fromUri(uri(1));
    const auto b = Location::fromUri(uri(2));
    TEST_CHECK(service.error().empty());
    luciole::waitForBackgroundJobs();
    until([&] { return !service.error().empty(); });
    TEST_CHECK(!service.busy() && !service.lookup(a) && readFile(fixture.file) == "not toml [");
    service.leave(a, {.line = 1, .column = 1});
    until([&] { return !service.busy(); });
    TEST_CHECK(service.error().empty() && service.lookup(a) && readFile(fixture.file).contains(a.uri()));
    // One that is there but not for this user, with a place left before that is known.
    writeFile(fixture.file, "schema_version = 1\n");
    fs::permissions(fixture.file, fs::perms::none);
    TextPlaceService other(fixture.file);
    other.setEnabled(true);
    other.leave(b, {.line = 1, .column = 1});
    until([&] { return !other.busy(); });
    TEST_CHECK(other.lookup(b));
  }

  // What cannot be written is told and stays known here.
  void saysWhenItCannotWrite() {
    const Fixture fixture;
    writeFile(fixture.folder.path() / "state", "a file where the folder has to be");
    TextPlaceService service(fixture.file);
    service.setEnabled(true);
    until([&] { return !service.busy(); });
    const auto a = Location::fromUri(uri(1));
    service.leave(a, {.line = 3, .column = 4});
    until([&] { return !service.busy(); });
    TEST_CHECK(!service.error().empty() && service.lookup(a));
  }
} // namespace

int main() {
  storesPlaces();
  skipsWhatIsWrong();
  keepsPlaces();
  forgetsPlaces();
  startsEmptyWhenItCannotRead();
  saysWhenItCannotWrite();
  return 0;
}
