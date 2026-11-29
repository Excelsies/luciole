#include "event_loop/glib_poll_source.h"
#include "fs/directory_session.h"
#include "fs/gio_ptr.h"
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
#include <gio/gio.h>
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

  void command(const std::vector<std::string>& args) {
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

  luciole::DirectoryEntry named(std::string name, std::string type) {
    luciole::DirectoryEntry entry;
    entry.name = std::move(name);
    entry.contentType = std::move(type);
    return entry;
  }

  // A file played by its name takes the video or audio path when the system's type is none or an application type
  // that is not text or a PDF; every other type keeps what it is.
  void namedMediaTakesTheMediaPath() {
    TEST_CHECK(luciole::thumbnailContentType(named("a.mxf", "application/mxf")) == "video/x-luciole-named");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "application/octet-stream")) == "video/x-luciole-named");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "")) == "video/x-luciole-named");
    TEST_CHECK(luciole::thumbnailContentType(named("a.flac", "application/x-example")) == "audio/x-luciole-named");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "video/mp4")) == "video/mp4");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "application/pdf")) == "application/pdf");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "application/json")) == "application/json");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "text/plain")) == "text/plain");
    TEST_CHECK(luciole::thumbnailContentType(named("a.mp4", "application/x-zerosize")) == "application/x-zerosize");
    TEST_CHECK(luciole::thumbnailContentType(named("a.txt", "application/octet-stream")) == "application/octet-stream");
  }

  // The poster of a file played by its name is kept under the entry as listed, so a lookup with that entry finds it,
  // and a sync of the folder that changed nothing keeps it.
  void aNamedVideosPosterIsKeptUnderItsRealEntry() {
    Folder folder;
    Pump pump;
    const auto clip = folder.root / "clip.mp4";
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=red:s=96x48:d=0.2", "-threads", "1", "-c:v",
         "mpeg4", clip.native()}
    );
    fs::rename(clip, folder.root / "clip.mxf");
    luciole::DirectorySession session;
    session.open(luciole::Location::fromPath(folder.root.native()));
    pump.until([&] { return session.snapshot().status != luciole::DirectoryStatus::Loading; });
    const luciole::DirectoryEntry* entry = nullptr;
    for (const auto& candidate : session.snapshot().entries) {
      entry = candidate.name == "clip.mxf" ? &candidate : entry;
    }
    TEST_CHECK(entry != nullptr && entry->contentType && entry->contentType->starts_with("application/"));
    luciole::ThumbnailService service;
    const auto poster = service.request(*entry, 256, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(poster != nullptr);
    pump.until([&] { return poster->ready; });
    TEST_CHECK(poster->pixels != nullptr);
    TEST_CHECK(service.prepared(*entry) == poster);
    service.synchronizeSources(session.snapshot());
    TEST_CHECK(service.prepared(*entry) == poster);
  }

  // A picture whose pixels do not fit the helper's memory is told as too large, not as damaged: the helper dies
  // reading it, and what the loader says of that is a detail the verdict must not depend on being worded as before.
  void aPictureThatStarvesTheHelperIsTooLarge() {
    Folder folder;
    Pump pump;
    const auto big = folder.root / "big.webp";
    command(
        {"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "color=c=gray:s=14000x14000", "-frames:v", "1",
         big.native()}
    );
    const auto entry = entryNamed(folder, pump, "big.webp");
    luciole::ThumbnailService service;
    const auto picture = service.request(entry, 1024, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(picture != nullptr);
    pump.until([&] { return picture->ready; }, 60s);
    TEST_CHECK(picture->pixels == nullptr);
    TEST_CHECK(picture->failure == luciole::ImageFailure::TooLarge);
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
  namedMediaTakesTheMediaPath();
  aNamedVideosPosterIsKeptUnderItsRealEntry();
  aPictureThatStarvesTheHelperIsTooLarge();
  std::println("thumbnail-cache: all checks passed");
  return 0;
}
