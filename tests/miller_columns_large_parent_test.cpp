#include "browser/miller_columns.h"
#include "event_loop/glib_poll_source.h"
#include "fs/gio_interop.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <poll.h>
#include <print>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using luciole::BrowserController;
  using luciole::DirectoryStatus;
  using luciole::Location;
  using luciole::MillerColumns;

  // A parent holding `siblings` files and one folder "child" that contains a/nested.
  class Fixture {
  public:
    explicit Fixture(std::size_t siblings) {
      fs::create_directories(parent / "child" / "a" / "nested");
      for (std::size_t i = 0; i < siblings; ++i) {
        std::ofstream(parent / ("file-" + std::to_string(i)));
      }
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
    luciole::test::TempFolder tempFolder{"luciole-miller-large"};
    fs::path parent = tempFolder.path();
  };

  class Pump {
  public:
    // False when `done` is still unmet after 8 seconds.
    bool until(const std::function<bool()>& done) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
      while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) {
          return false;
        }
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
        m_source.dispatch(fds, start);
      }
      return true;
    }
    void ready(const BrowserController& browser) {
      TEST_CHECK(until([&] { return browser.model().snapshot().status != DirectoryStatus::Loading; }));
      TEST_CHECK(browser.model().snapshot().status == DirectoryStatus::Ready);
    }
    void loaded(MillerColumns& columns) {
      const auto count = columns.columns().size();
      for (auto i = count > 3 ? count - 3 : 0; i < count; ++i) {
        columns.load(i);
      }
      TEST_CHECK(until([&] {
        columns.synchronize();
        return std::ranges::all_of(columns.columns(), [](const auto& column) {
          return column->browser->model().snapshot().status != DirectoryStatus::Loading;
        });
      }));
      columns.synchronize();
    }

  private:
    GlibPollSource m_source;
  };

  luciole::EntryId entry(const BrowserController& browser, const std::string& name) {
    for (const auto& item : browser.model().snapshot().entries) {
      if (item.name == name) {
        return item.id;
      }
    }
    throw std::runtime_error("missing entry: " + name);
  }

  // Start inside the child, make it the first column, go up past it and expect it selected in the parent.
  void upSelectsChild(std::size_t siblings) {
    Fixture fixture(siblings);
    Pump pump;
    const auto child = fixture.parent / "child";
    BrowserController source({}, false);
    source.open(Location::fromPath((child / "a" / "nested").native()));
    pump.ready(source);
    MillerColumns columns;
    std::optional<Location> root = Location::fromPath(child.native());
    columns.setRootCallback([&](const Location& location) { return location == root; });
    columns.start(source);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 3 && columns.columns().front()->location == root);
    columns.focus(0);
    TEST_CHECK(columns.up());
    columns.load(0);
    pump.loaded(columns);
    TEST_CHECK(columns.columns().size() == 4 && columns.focused() == 0);
    const auto& parent = columns.active();
    // The facts of a long folder arrive after it is listed; the selection follows them.
    const bool selectedInTime = pump.until([&] {
      columns.synchronize();
      return parent.model().selection().selected.contains(entry(parent, "child"));
    });
    TEST_CHECK(selectedInTime); // the child stayed unselected 8 seconds after its parent column listed it
    TEST_CHECK(parent.model().snapshot().entries.size() == siblings + 1);
    TEST_CHECK(parent.model().selection().selected.contains(entry(parent, "child")));
  }
} // namespace

int main() {
  try {
    upSelectsChild(99);
    upSelectsChild(599);
    std::println("Miller column large parent checks passed");
    return 0;
  } catch (const std::exception& error) {
    std::println(stderr, "{}", error.what());
    return 1;
  }
}
