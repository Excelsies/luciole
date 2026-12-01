#include "thumbnail_cache_rig.h"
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
  using namespace luciole::test::thumbcache;

  void writePicture(const fs::path& path) {
    LoadedImageFile image{.rgba = std::vector<std::uint8_t>(64U * 64U * 4U, 200), .width = 64, .height = 64};
    const auto bytes = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(bytes.has_value());
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    TEST_CHECK(static_cast<bool>(stream));
  }

  std::size_t helperStarts(const fs::path& log) {
    std::ifstream stream(log);
    return static_cast<std::size_t>(std::count(std::istreambuf_iterator<char>(stream), {}, '\n'));
  }

  // The wall-clock limit of the stalled helper, which also covers its start-up, and the one second the service waits
  // before it asks again after the first time-out. The limit leaves a helper that is slow to start room to log.
  constexpr auto kLimit = 1000ms;
  constexpr auto kFastRetry = 1s;

  // A picture whose helper never makes its limit is asked again once soon, then at the pace of any other failure,
  // however often the view draws it.
  void aStalledHelperIsNotAskedEverySecond() {
    Folder folder;
    Pump pump;
    writePicture(folder.root / "stalled.png");
    const auto log = folder.root / "helper-starts";
    ::setenv("LUCIOLE_TEST_HELPER_LOG", log.c_str(), 1);
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", std::to_string(kLimit.count()).c_str(), 1);
    const auto found = entryNamed(folder, pump, "stalled.png");
    {
      luciole::ThumbnailService service;
      std::shared_ptr<const luciole::FileIconImage> held;
      const auto frame = [&] {
        held = service.request(found, 128);
        service.endFrame();
      };
      // The first start, and the one fast retry: waited for as long as the machine takes to make both.
      pump.until([&] {
        frame();
        return helperStarts(log) >= 2;
      });
      // A helper asked again at the fast pace would start a third time one limit and one retry after the second.
      const auto end = std::chrono::steady_clock::now() + kLimit + kFastRetry + 1s;
      pump.until([&] {
        frame();
        return std::chrono::steady_clock::now() >= end;
      });
    }
    // The service is gone before the variables are, so no worker reads them.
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
  std::println("thumbnail-cache: all checks passed");
  return 0;
}
