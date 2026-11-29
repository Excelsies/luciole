#include "event_loop/glib_poll_source.h"
#include "fs/directory_session.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <poll.h>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

// What the thumbnail cache keeps for one file, and how often it asks a helper again.
namespace {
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
      ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/luciole-thumbnail-test-no-session", 1);
      ::setenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/luciole-thumbnail-test-no-system", 1);
    }
  };

  void writePicture(const fs::path& path) {
    LoadedImageFile image{.rgba = std::vector<std::uint8_t>(64U * 64U * 4U, 200), .width = 64, .height = 64};
    const auto bytes = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(bytes.has_value());
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    TEST_CHECK(static_cast<bool>(stream));
  }

  luciole::DirectoryEntry entryNamed(const Folder& folder, Pump& pump, const std::string& name) {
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

  std::size_t helperStarts(const fs::path& log) {
    std::ifstream stream(log);
    return static_cast<std::size_t>(std::count(std::istreambuf_iterator<char>(stream), {}, '\n'));
  }

  // A picture whose helper never makes its limit is asked again once soon, then at the pace of any other failure,
  // however often the view draws it.
  void aStalledHelperIsNotAskedEverySecond() {
    Folder folder;
    Pump pump;
    writePicture(folder.root / "stalled.png");
    const auto log = folder.root / "helper-starts";
    ::setenv("LUCIOLE_TEST_HELPER_LOG", log.c_str(), 1);
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "300", 1);
    const auto found = entryNamed(folder, pump, "stalled.png");
    luciole::ThumbnailService service;
    const auto end = std::chrono::steady_clock::now() + 5s;
    std::shared_ptr<const luciole::FileIconImage> held;
    pump.until([&] {
      held = service.request(found, 128);
      service.endFrame();
      return std::chrono::steady_clock::now() >= end;
    });
    // The first start, and the one fast retry.
    TEST_CHECK(helperStarts(log) == 2);
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    ::unsetenv("LUCIOLE_TEST_HELPER_LOG");
  }
} // namespace

int main(int argc, char** argv) {
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    // The image helper of these tests logs its start and then never finishes.
    if (const char* log = std::getenv("LUCIOLE_TEST_HELPER_LOG")) {
      const int fd = ::open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
      TEST_CHECK(fd >= 0);
      TEST_CHECK(::write(fd, "x\n", 2) == 2);
      ::close(fd);
      ::sleep(30);
      return 1;
    }
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  aStalledHelperIsNotAskedEverySecond();
  std::println("thumbnail-cache: all checks passed");
  return 0;
}
