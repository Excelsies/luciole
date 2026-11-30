#pragma once

#include "event_loop/glib_poll_source.h"
#include "fs/directory_session.h"
#include "fs/gio_ptr.h"
#include "system_data_dirs.h"
#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <vector>

// A private folder with its own cache and configuration, a main-context pump, and real helper programs, for the
// thumbnail cache tests.
namespace luciole::test::thumbcache {
  namespace fs = std::filesystem;
  using namespace std::chrono_literals;

  class Pump {
  public:
    void until(const std::function<bool()>& done, std::chrono::milliseconds limit = 20s) {
      const auto deadline = std::chrono::steady_clock::now() + limit;
      while (!done()) {
        TEST_CHECK(std::chrono::steady_clock::now() < deadline);
        std::vector<pollfd> fds;
        const auto start = m_source.addPollFds(fds);
        const int requested = m_source.pollTimeoutMs();
        TEST_CHECK(::poll(fds.data(), fds.size(), requested < 0 ? 20 : std::min(requested, 20)) >= 0);
        m_source.dispatch(fds, start);
      }
    }

  private:
    GlibPollSource m_source;
  };

  struct Folder {
    luciole::test::TempFolder temp{"luciole-thumbnail-cache"};
    fs::path root = temp.path();
    Folder() {
      fs::create_directory(root / "home");
      ::setenv("HOME", (root / "home").c_str(), 1);
      ::setenv("XDG_CACHE_HOME", (root / "cache").c_str(), 1);
      ::setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
      ::setenv("XDG_DATA_HOME", (root / "data").c_str(), 1);
      luciole::test::noSystemData(); // no installed thumbnailer of this machine answers a request
      ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/luciole-thumbnail-test-no-session", 1);
      ::setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/luciole-thumbnail-test-no-system", 1);
    }
  };

  inline luciole::DirectoryEntry entryNamed(const Folder& folder, Pump& pump, const std::string& name) {
    luciole::DirectorySession session;
    session.open(luciole::Location::fromPath(folder.root.native()));
    pump.until([&] { return session.snapshot().status != luciole::DirectoryStatus::Loading; });
    TEST_CHECK(session.snapshot().status == luciole::DirectoryStatus::Ready);
    for (const auto& entry : session.snapshot().entries) {
      if (entry.name == name) {
        return entry;
      }
    }
    throw std::runtime_error("missing thumbnail cache fixture");
  }

  inline void command(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& arg : args) {
      argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    const luciole::GioPtr<GSubprocess> process(g_subprocess_newv(
        argv.data(),
        static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr
    ));
    TEST_CHECK(process && g_subprocess_wait_check(process.get(), nullptr, nullptr));
  }

  inline bool hasFfmpeg() {
    const luciole::GString found(g_find_program_in_path("ffmpeg"));
    return found != nullptr;
  }
} // namespace luciole::test::thumbcache
