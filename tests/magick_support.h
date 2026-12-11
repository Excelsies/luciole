#pragma once

#include "fs/gio_ptr.h"
#include "fs/posix_fd.h"
#include "own_picture_support.h"
#include "table_fixture.h"
#include "test_check.h"
#include "thumbnails/thumbnail_provider.h"

#include <cstdint>
#include <cstdlib>
#include <expected>
#include <fcntl.h>
#include <filesystem>
#include <gio/gio.h>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// Pictures for the ImageMagick path, built by the tests, and a run of the real thumbnail helper over a file.
namespace luciole::test::magick {
  namespace own = luciole::test::own;

  inline constexpr int kSkipped = 77;

  // The tests need both programs and a Bubblewrap that can make its namespaces here; without, the test is skipped.
  inline bool toolsWork() {
    const GString magick(g_find_program_in_path("magick")), bwrap(g_find_program_in_path("bwrap"));
    if (!magick || !bwrap) {
      return false;
    }
    gint status = 0;
    const char* probe[]{bwrap.get(), "--unshare-all", "--ro-bind", "/usr", "/usr", "--ro-bind-try", "/lib64",
                        "/lib64",    "--ro-bind-try", "/lib",      "/lib", "--",   "/usr/bin/true", nullptr};
    return g_spawn_sync(
               nullptr, const_cast<char**>(probe), nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr,
               &status, nullptr
           )
        && g_spawn_check_wait_status(status, nullptr);
  }

  // The picture of the tests: 4 x 3, and the color of each pixel as an independent literal rule.
  inline constexpr int kWidth = 4, kHeight = 3;
  inline own::Pixel pixelAt(int x, int y) {
    return {
        static_cast<std::uint8_t>(x * 60), static_cast<std::uint8_t>(y * 100),
        static_cast<std::uint8_t>(200 - x * 10 + y), 255
    };
  }

  // A Photoshop file: 8 bit RGB, no compression, one merged image.
  inline own::Bytes flatPsd() {
    own::Bytes out;
    own::put(out, "8BPS");
    own::be16(out, 1);
    out.insert(out.end(), 6, 0);
    own::be16(out, 3);
    own::be32(out, kHeight);
    own::be32(out, kWidth);
    own::be16(out, 8);
    own::be16(out, 3); // RGB
    for (int section = 0; section < 3; ++section) {
      own::be32(out, 0); // color mode data, image resources, layer and mask information
    }
    own::be16(out, 0); // raw
    for (std::size_t channel = 0; channel < 3; ++channel) {
      for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
          out.push_back(pixelAt(x, y)[channel]);
        }
      }
    }
    return out;
  }

  // An ImageMagick file: a text header, then 8 bit RGB.
  inline own::Bytes flatMiff() {
    own::Bytes out;
    own::put(
        out,
        "id=ImageMagick  version=1.0\nclass=DirectClass colors=0 alpha-trait=Undefined\ncolumns=4 rows=3 "
        "depth=8\n\f\n:\x1a"
    );
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        const auto pixel = pixelAt(x, y);
        out.insert(out.end(), pixel.begin(), pixel.begin() + 3);
      }
    }
    return out;
  }

  // A TIFF, little endian, uncompressed: RGB at 8 bits a sample, or CMYK with an alpha sample at 16, which stands for
  // the test picture. The loaders read the first and refuse the second.
  inline own::Bytes flatTiff(bool cmyk) {
    const std::uint32_t samples = cmyk ? 5 : 3, bits = cmyk ? 16 : 8;
    const std::uint16_t entries = cmyk ? 12 : 11;
    const std::uint32_t ifd = 8, bitsAt = ifd + 2 + entries * 12U + 4;
    const std::uint32_t dataAt = bitsAt + samples * 2;
    own::Bytes out;
    own::put(out, "II");
    own::le16(out, 42);
    own::le32(out, ifd);
    own::le16(out, entries);
    const auto entry = [&](std::uint16_t tag, std::uint16_t type, std::uint32_t count, std::uint32_t value) {
      own::le16(out, tag);
      own::le16(out, type);
      own::le32(out, count);
      own::le32(out, value);
    };
    entry(256, 3, 1, kWidth);
    entry(257, 3, 1, kHeight);
    entry(258, 3, samples, bitsAt);
    entry(259, 3, 1, 1);
    entry(262, 3, 1, cmyk ? 5 : 2);
    entry(273, 4, 1, dataAt);
    entry(277, 3, 1, samples);
    entry(278, 3, 1, kHeight);
    entry(279, 4, 1, kWidth * kHeight * samples * bits / 8);
    entry(284, 3, 1, 1);
    entry(332, 3, 1, 1);
    if (cmyk) {
      entry(338, 3, 1, 2); // the fifth sample is unassociated alpha
    }
    own::le32(out, 0);
    for (std::uint32_t i = 0; i < samples; ++i) {
      own::le16(out, bits);
    }
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        for (std::size_t c = 0; c < 3; ++c) {
          if (cmyk) {
            own::le16(out, (255 - pixelAt(x, y)[c]) * 257U);
          } else {
            out.push_back(pixelAt(x, y)[c]);
          }
        }
        if (cmyk) {
          own::le16(out, 0);     // no black
          own::le16(out, 65535); // opaque
        }
      }
    }
    return out;
  }

  inline void writeBytes(const std::filesystem::path& path, const own::Bytes& bytes) {
    luciole::test::table::writeFile(path, {reinterpret_cast<const char*>(bytes.data()), bytes.size()});
  }

  // The helper's answer for the file as the service asks for it.
  inline std::expected<LoadedImageFile, std::string>
  render(const std::filesystem::path& path, std::string_view mime, int side = 64, ThumbnailOptions options = {}) {
    const luciole::Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    TEST_CHECK(file.valid());
    const luciole::GioPtr<GCancellable> cancel(g_cancellable_new());
    return luciole::renderThumbnailProvider(file.get(), std::string(mime), side, options, cancel.get());
  }

  // The picture is the test picture at its own size, each sample within `tolerance`.
  inline void expectTestPicture(const LoadedImageFile& image, int tolerance) {
    TEST_CHECK(image.width == kWidth && image.height == kHeight);
    TEST_CHECK(image.sourceWidth == kWidth && image.sourceHeight == kHeight);
    TEST_CHECK(image.rgba.size() == static_cast<std::size_t>(kWidth * kHeight * 4));
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        for (std::size_t c = 0; c < 4; ++c) {
          const int got = image.rgba[static_cast<std::size_t>(y * kWidth + x) * 4 + c];
          const int want = pixelAt(x, y)[c];
          if (got < want - tolerance || got > want + tolerance) {
            std::println(stderr, "pixel {},{} channel {}: {} instead of {}", x, y, c, got, want);
          }
          TEST_CHECK(got >= want - tolerance && got <= want + tolerance);
        }
      }
    }
  }
} // namespace luciole::test::magick
