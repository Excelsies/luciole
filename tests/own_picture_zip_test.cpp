#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "imaging/image_failure.h"
#include "table_fixture.h"
#include "test_check.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_provider.h"
#include "thumbnails/thumbnail_worker.h"

#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// OpenRaster and Krita files: ZIP archives whose merged picture is a PNG, read in the thumbnail helper.
namespace {
  using namespace luciole::test::table;
  using luciole::ImageFailure;

  // A 3 x 2 picture with a partly transparent corner, as the PNG a painting program stores as its merged image.
  std::string mergedPng(int width = 3, int height = 2) {
    LoadedImageFile image{
        .rgba = std::vector<std::uint8_t>(static_cast<std::size_t>(width * height * 4)),
        .width = width,
        .height = height,
        .sourceWidth = width,
        .sourceHeight = height
    };
    for (std::size_t i = 0; i < image.rgba.size() / 4; ++i) {
      image.rgba[i * 4] = static_cast<std::uint8_t>(i * 40 % 256);
      image.rgba[i * 4 + 1] = static_cast<std::uint8_t>(255 - i * 20 % 256);
      image.rgba[i * 4 + 2] = static_cast<std::uint8_t>(i * 7 % 256);
      image.rgba[i * 4 + 3] = i == 0 ? 128 : 255;
    }
    const auto png = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(png.has_value());
    return {png->begin(), png->end()};
  }

  std::expected<LoadedImageFile, std::string>
  render(const std::filesystem::path& path, std::string_view mime, int side = 64) {
    const luciole::Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    TEST_CHECK(file.valid());
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    return luciole::renderThumbnailProvider(file.get(), std::string(mime), side, {}, cancel.get());
  }

  void expectGradient(const LoadedImageFile& image) {
    TEST_CHECK(image.width == 3 && image.height == 2 && image.sourceWidth == 3 && image.sourceHeight == 2);
    constexpr std::array<std::array<std::uint8_t, 4>, 6> expected{{
        {0, 255, 0, 128},
        {40, 235, 7, 255},
        {80, 215, 14, 255},
        {120, 195, 21, 255},
        {160, 175, 28, 255},
        {200, 155, 35, 255},
    }};
    for (std::size_t i = 0; i < expected.size(); ++i) {
      for (std::size_t c = 0; c < 4; ++c) {
        TEST_CHECK(image.rgba[i * 4 + c] == expected[i][c]);
      }
    }
  }

  void expectFailure(const std::filesystem::path& path, std::string_view mime, ImageFailure kind) {
    const auto image = render(path, mime);
    if (image || luciole::imageFailureOf(image.error()) != kind) {
      std::println(stderr, "{}: {}", path.filename().string(), image ? "decoded" : image.error());
    }
    TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == kind);
  }

  void readsTheMergedPicture(const TemporaryFolder& folder) {
    const auto ora = folder.path() / "paint.ora";
    writeZip(
        ora,
        {{"mimetype", "image/openraster"},
         {"stack.xml", "<image/>"},
         {"data/layer.png", "not the one"},
         {"mergedimage.png", mergedPng()},
         {"Thumbnails/thumbnail.png", "no"}},
        true, false
    );
    const auto image = render(ora, "image/openraster");
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    expectGradient(*image);
    const auto kra = folder.path() / "paint.kra";
    writeZip(
        kra, {{"mimetype", "application/x-krita"}, {"maindoc.xml", "<DOC/>"}, {"mergedimage.png", mergedPng()}}, true,
        false
    );
    const auto krita = render(kra, "image/x-krita");
    TEST_CHECK(krita.has_value());
    expectGradient(*krita);
    // A picture larger than the size asked for is scaled, and keeps the size it has.
    const auto large = folder.path() / "large.ora";
    writeZip(large, {{"mimetype", "image/openraster"}, {"mergedimage.png", mergedPng(100, 40)}}, true, false);
    const auto scaled = render(large, "image/openraster", 50);
    TEST_CHECK(scaled && scaled->width == 50 && scaled->height == 20);
    TEST_CHECK(scaled && scaled->sourceWidth == 100 && scaled->sourceHeight == 40);
  }

  void refusesWhatIsNotAPicture(const TemporaryFolder& folder) {
    const auto write = [&](const char* name, const std::vector<ZipMember>& members) {
      const auto path = folder.path() / name;
      writeZip(path, members, true, false);
      return path;
    };
    expectFailure(
        write("none.ora", {{"mimetype", "image/openraster"}, {"stack.xml", "<image/>"}}), "image/openraster",
        ImageFailure::Unreadable
    );
    expectFailure(
        write("epub.ora", {{"mimetype", "application/epub+zip"}, {"mergedimage.png", mergedPng()}}), "image/openraster",
        ImageFailure::Unreadable
    );
    expectFailure(
        write("typeless.ora", {{"mergedimage.png", mergedPng()}}), "image/openraster", ImageFailure::Unreadable
    );
    expectFailure(
        write("fake.ora", {{"mimetype", "image/openraster"}, {"mergedimage.png", "not a png at all"}}),
        "image/openraster", ImageFailure::Unreadable
    );
    expectFailure(
        write(
            "twice.ora",
            {{"mimetype", "image/openraster"}, {"mergedimage.png", mergedPng()}, {"mergedimage.png", mergedPng()}}
        ),
        "image/openraster", ImageFailure::Unreadable
    );
    const auto text = folder.path() / "plain.ora";
    writeFile(text, "this is not an archive at all");
    expectFailure(text, "image/openraster", ImageFailure::Unreadable);
    // Cut short inside the picture: damaged, never a crash. (An archive read from its start has its members whole
    // before the directory at its end, so a cut there loses nothing.)
    const auto whole = folder.path() / "whole.ora";
    writeZip(whole, {{"mimetype", "image/openraster"}, {"mergedimage.png", mergedPng()}}, true, false);
    std::string bytes;
    {
      std::ifstream in(whole, std::ios::binary);
      bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    const auto inside = bytes.find("IEND");
    TEST_CHECK(inside != std::string::npos);
    for (const std::size_t length : {std::size_t{4}, std::size_t{30}, std::size_t{60}, inside}) {
      const auto cut = folder.path() / "cut.ora";
      writeFile(cut, bytes.substr(0, length));
      expectFailure(cut, "image/openraster", ImageFailure::Unreadable);
    }
    // Every few prefixes and single-byte changes: a picture or a refusal, never a helper that died.
    std::uint32_t state = 0x2545F491U;
    const auto next = [&] {
      state = state * 1664525U + 1013904223U;
      return state >> 8;
    };
    const auto survives = [&](const std::string& damaged) {
      const auto path = folder.path() / "fuzz.ora";
      writeFile(path, damaged);
      const auto image = render(path, "image/openraster");
      TEST_CHECK(image.has_value() || !image.error().contains("signal"));
    };
    for (std::size_t length = 1; length < bytes.size(); length += 9) {
      survives(bytes.substr(0, length));
    }
    for (int i = 0; i < 40; ++i) {
      auto copy = bytes;
      copy[next() % copy.size()] = static_cast<char>(next());
      survives(copy);
    }
    // A member that unpacks to more than a picture file may hold is too large, whatever its packed size.
    const auto bomb = folder.path() / "bomb.ora";
    writeZip(
        bomb, {{"mimetype", "image/openraster"}, {"mergedimage.png", std::string(70U * 1024U * 1024U, '\0')}}, false,
        true
    );
    expectFailure(bomb, "image/openraster", ImageFailure::TooLarge);
  }
} // namespace

int main(int argc, char** argv) {
  std::vector<std::string_view> args;
  for (int i = 1; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  const TemporaryFolder folder;
  readsTheMergedPicture(folder);
  refusesWhatIsNotAPicture(folder);
  std::println("own-picture-zip: all checks passed");
  return 0;
}
