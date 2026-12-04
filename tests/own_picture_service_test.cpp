#include "core/log.h"
#include "fs/gio_ptr.h"
#include "imaging/image_failure.h"
#include "own_picture_support.h"
#include "table_fixture.h"
#include "thumbnail_cache_rig.h"
#include "thumbnails/thumbnail_codec.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"

#include <array>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Files of formats the application reads itself, in a real folder, asked of the real thumbnail service as a preview:
// the system's type of each file, the helper process and the reader, end to end.
namespace {
  using namespace luciole::test::thumbcache;
  using luciole::ThumbnailPurpose;
  using luciole::test::own::Bytes;

  std::shared_ptr<const luciole::FileIconImage>
  preview(luciole::ThumbnailService& service, Pump& pump, const luciole::DirectoryEntry& entry) {
    std::shared_ptr<const luciole::FileIconImage> held;
    pump.until([&] {
      held = service.request(entry, 64, true, ThumbnailPurpose::Preview);
      service.endFrame();
      return held && held->ready;
    });
    return held;
  }

  void write(const Folder& folder, const std::string& name, const Bytes& bytes) {
    std::ofstream out(folder.root / name, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    TEST_CHECK(out.good());
  }

  using Colors = std::array<std::array<int, 3>, 6>;
  // A red, a green and a blue pixel above three grays: what the files but the FITS one hold.
  constexpr Colors kColors{{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {0, 0, 0}, {128, 128, 128}, {255, 255, 255}}};
  // The FITS file is gray, stretched from its smallest to its largest value.
  constexpr Colors kStretched{
      {{153, 153, 153}, {204, 204, 204}, {255, 255, 255}, {0, 0, 0}, {51, 51, 51}, {102, 102, 102}}
  };

  void expectPicture(const luciole::FileIconImage& image, const std::string& what, const Colors& expected) {
    if (!image.pixels) {
      std::println(stderr, "{}: no picture, failure {}", what, static_cast<int>(image.failure));
    }
    TEST_CHECK(image.pixels);
    TEST_CHECK(image.pixels->width == 3 && image.pixels->height == 2);
    TEST_CHECK(image.pixels->sourceWidth == 3 && image.pixels->sourceHeight == 2);
    for (std::size_t pixel = 0; pixel < 6; ++pixel) {
      for (std::size_t c = 0; c < 3; ++c) {
        TEST_CHECK(std::abs(static_cast<int>(image.pixels->rgba[pixel * 4 + c]) - expected[pixel][c]) <= 1);
      }
    }
  }

  Bytes pamFile() {
    Bytes out;
    luciole::test::own::put(out, "P7\nWIDTH 3\nHEIGHT 2\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n");
    out.insert(out.end(), {255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 128, 128, 128, 255, 255, 255});
    return out;
  }

  Bytes fitsFile() {
    std::string text;
    for (const auto& [key, value] :
         {std::pair<std::string_view, std::string_view>{"SIMPLE", "T"},
          {"BITPIX", "8"},
          {"NAXIS", "2"},
          {"NAXIS1", "3"},
          {"NAXIS2", "2"}}) {
      std::string card(key);
      card.resize(8, ' ');
      card += "= ";
      card.append(20 - value.size(), ' ');
      card += value;
      card.resize(80, ' ');
      text += card;
    }
    text += std::string("END").append(77, ' ');
    text.resize(2880, ' ');
    Bytes out(text.begin(), text.end());
    // Bottom row first, stretched from the smallest to the largest value.
    out.insert(out.end(), {10, 20, 30, 40, 50, 60});
    out.resize(5760, 0);
    return out;
  }

  Bytes farbfeldFile() {
    Bytes out;
    luciole::test::own::put(out, "farbfeld");
    luciole::test::own::be32(out, 3);
    luciole::test::own::be32(out, 2);
    const std::uint8_t pixels[6][3] = {{255, 0, 0}, {0, 255, 0},     {0, 0, 255},
                                       {0, 0, 0},   {128, 128, 128}, {255, 255, 255}};
    out.resize(16);
    for (const auto& pixel : pixels) {
      for (const auto value : {pixel[0], pixel[1], pixel[2], std::uint8_t{255}}) {
        out.push_back(value);
        out.push_back(value);
      }
    }
    return out;
  }

  std::string mergedPng() {
    LoadedImageFile image{.rgba = {}, .width = 3, .height = 2, .sourceWidth = 3, .sourceHeight = 2};
    for (const std::uint8_t v : {255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 128, 128, 128, 255, 255, 255}) {
      image.rgba.push_back(v);
      if (image.rgba.size() % 4 == 3) {
        image.rgba.push_back(255);
      }
    }
    const auto png = luciole::writeThumbnailPng({.image = image, .text = {}});
    TEST_CHECK(png.has_value());
    return {png->begin(), png->end()};
  }

  void filesOfTheOwnFormatsHavePreviews(const Folder& folder, Pump& pump) {
    write(folder, "sky.fits", fitsFile());
    write(folder, "image.pam", pamFile());
    write(folder, "image.ff", farbfeldFile());
    luciole::test::table::writeZip(
        folder.root / "paint.kra", {{"mimetype", "application/x-krita"}, {"mergedimage.png", mergedPng()}}, true, false
    );
    luciole::test::table::writeZip(
        folder.root / "paint.ora", {{"mimetype", "image/openraster"}, {"mergedimage.png", mergedPng()}}, true, false
    );
    luciole::ThumbnailService service;
    for (const std::string name : {"sky.fits", "image.pam", "image.ff", "paint.kra", "paint.ora"}) {
      const auto entry = entryNamed(folder, pump, name);
      const auto shown = preview(service, pump, entry);
      expectPicture(
          *shown, name + " (" + std::string(entry.contentType.value_or("")) + ")",
          name == "sky.fits" ? kStretched : kColors
      );
    }
  }

  void aDamagedFileSaysWhy(const Folder& folder, Pump& pump) {
    write(folder, "bad.pam", Bytes{'P', '7', '\n', 'x'});
    luciole::test::table::writeZip(folder.root / "bad.kra", {{"mimetype", "application/x-krita"}}, true, false);
    luciole::ThumbnailService service;
    for (const std::string name : {"bad.pam", "bad.kra"}) {
      const auto shown = preview(service, pump, entryNamed(folder, pump, name));
      TEST_CHECK(!shown->pixels && shown->failure == luciole::ImageFailure::Unreadable);
    }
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
  initLogLevelFromEnvironment();
  Folder folder;
  fs::create_directories(folder.root / "cache");
  Pump pump;
  filesOfTheOwnFormatsHavePreviews(folder, pump);
  aDamagedFileSaysWhy(folder, pump);
  std::println("own-picture-service: all checks passed");
  return 0;
}
