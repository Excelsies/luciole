#include "imaging/image_failure.h"
#include "imaging/raster_decoder.h"
#include "test_check.h"

#include <array>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// Raster formats the installed loaders read although GdkPixbuf lists no loader for their type, and what a picture
// that cannot be decoded says of why.
namespace {
  using luciole::ImageFailure;
  using Bytes = std::vector<std::uint8_t>;

  constexpr std::uint64_t kBudget = 1'000'000;

  // A 16 x 16 solid blue JPEG 2000 file, JP2 wrapped.
  constexpr std::array kJp2{
      0x00, 0x00, 0x00, 0x0C, 0x6A, 0x50, 0x20, 0x20, 0x0D, 0x0A, 0x87, 0x0A, 0x00, 0x00, 0x00, 0x14, 0x66, 0x74, 0x79,
      0x70, 0x6A, 0x70, 0x32, 0x20, 0x00, 0x00, 0x00, 0x00, 0x6A, 0x70, 0x32, 0x20, 0x00, 0x00, 0x00, 0x2D, 0x6A, 0x70,
      0x32, 0x68, 0x00, 0x00, 0x00, 0x16, 0x69, 0x68, 0x64, 0x72, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10, 0x00,
      0x03, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0x63, 0x6F, 0x6C, 0x72, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x12, 0x00, 0x00, 0x00, 0xB9, 0x6A, 0x70, 0x32, 0x63, 0xFF, 0x4F, 0xFF, 0x51, 0x00, 0x2F, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x10, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
      0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x07, 0x01, 0x01, 0x07, 0x02, 0x02,
      0x07, 0x02, 0x02, 0xFF, 0x52, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x06, 0x02, 0x02, 0x00, 0x00, 0xFF, 0x5C,
      0x00, 0x29, 0x22, 0x7F, 0x20, 0x7E, 0xE0, 0x7E, 0xE0, 0x7E, 0xA0, 0x76, 0xF0, 0x76, 0xF0, 0x76, 0xC0, 0x6F, 0x00,
      0x6F, 0x00, 0x6E, 0xE0, 0x67, 0x50, 0x67, 0x50, 0x67, 0x68, 0x50, 0x05, 0x50, 0x05, 0x50, 0x47, 0x57, 0xD3, 0x57,
      0xD3, 0x57, 0x62, 0xFF, 0x64, 0x00, 0x10, 0x00, 0x01, 0x4C, 0x61, 0x76, 0x63, 0x36, 0x33, 0x2E, 0x31, 0x2E, 0x31,
      0x30, 0x32, 0xFF, 0x90, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x31, 0x00, 0x01, 0xFF, 0x93, 0xC3, 0xF9, 0x03,
      0x09, 0x9B, 0x7F, 0xC7, 0xF8, 0x03, 0x01, 0x61, 0x7F, 0xC3, 0xF9, 0x02, 0x09, 0xE3, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD9,
  };

  Bytes jp2() { return {kJp2.begin(), kJp2.end()}; }

  // The same picture as a bare codestream: everything from the SOC marker.
  Bytes codestream() {
    const auto whole = jp2();
    for (std::size_t i = 0; i + 4 <= whole.size(); ++i) {
      if (whole[i] == 0xFF && whole[i + 1] == 0x4F && whole[i + 2] == 0xFF && whole[i + 3] == 0x51) {
        return {whole.begin() + static_cast<std::ptrdiff_t>(i), whole.end()};
      }
    }
    TEST_CHECK(false);
    return {};
  }

  void put32(Bytes& out, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
      out.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFFU));
    }
  }

  // An 8 x 8 DXT1 picture: four blocks of one color.
  Bytes dds() {
    Bytes out{'D', 'D', 'S', ' '};
    put32(out, 124);
    put32(out, 0x1007 | 0x80000); // caps, height, width, pixel format, linear size
    put32(out, 8);
    put32(out, 8);
    put32(out, 32);
    put32(out, 0);
    put32(out, 1);
    for (int i = 0; i < 11; ++i) {
      put32(out, 0);
    }
    put32(out, 32);
    put32(out, 4); // a four-character code
    out.insert(out.end(), {'D', 'X', 'T', '1'});
    for (int i = 0; i < 5; ++i) {
      put32(out, 0);
    }
    put32(out, 0x1000);
    for (int i = 0; i < 4; ++i) {
      put32(out, 0);
    }
    for (int block = 0; block < 4; ++block) {
      out.insert(out.end(), {0x1F, 0x00, 0x1F, 0x00, 0, 0, 0, 0}); // blue
    }
    return out;
  }

  // A 2 x 2 Radiance picture in flat RGBE: the colors are not run-length coded below eight pixels per row.
  Bytes radiance() {
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    Bytes out(header.begin(), header.end());
    for (int pixel = 0; pixel < 4; ++pixel) {
      out.insert(out.end(), {128, 64, 32, 129});
    }
    return out;
  }

  Bytes text(std::string_view value) { return {value.begin(), value.end()}; }

  void decodes(const Bytes& bytes, std::string_view type, int width, int height) {
    const auto image = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, type);
    if (!image) {
      std::println("{}: {}", type, image.error());
    }
    TEST_CHECK(image.has_value());
    TEST_CHECK(image->width == width && image->height == height);
    TEST_CHECK(image->sourceWidth == width && image->sourceHeight == height);
    TEST_CHECK(image->rgba.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  }

  // Types GdkPixbuf has no loader for, or lists under another name, go to the loaders that name them.
  void formatsOnlyTheSystemLoadersKnow() {
    decodes(dds(), "image/vnd.ms-dds", 8, 8);
    decodes(radiance(), "image/vnd.radiance", 2, 2);
    decodes(jp2(), "image/jp2", 16, 16);
    decodes(codestream(), "image/x-jp2-codestream", 16, 16);
    // The blue of the JPEG 2000 picture comes through.
    const auto blue = luciole::decodeRasterImage(jp2(), 64, kBudget, nullptr, "image/jp2");
    TEST_CHECK(blue && blue->rgba[2] > blue->rgba[0] && blue->rgba[3] == 255);
  }

  void failuresSayWhy() {
    // No loader anywhere for the type: unsupported.
    const auto psd = luciole::decodeRasterImage(
        text("8BPS\x00\x01 not a real file"), 64, kBudget, nullptr, "image/vnd.adobe.photoshop"
    );
    TEST_CHECK(!psd && luciole::imageFailureOf(psd.error()) == ImageFailure::Unsupported);
    const auto unknown =
        luciole::decodeRasterImage(text("no loader for this"), 64, kBudget, nullptr, "image/x-no-such-format");
    TEST_CHECK(!unknown && luciole::imageFailureOf(unknown.error()) == ImageFailure::Unsupported);
    // A format glycin tells by its file name only, which the worker is not given, is unsupported too.
    const auto xbm = luciole::decodeRasterImage(
        text("#define t_width 8\n#define t_height 2\nstatic unsigned char t_bits[] = {0x0f, 0xf0};\n"), 64, kBudget,
        nullptr, "image/x-xbitmap"
    );
    TEST_CHECK(!xbm && luciole::imageFailureOf(xbm.error()) == ImageFailure::Unsupported);
    // A loader that refuses the bytes: unreadable, in both decoders.
    const auto jpeg = luciole::decodeRasterImage(
        text("\xFF\xD8\xFF\xE0 garbage after the marker"), 64, kBudget, nullptr, "image/jpeg"
    );
    TEST_CHECK(!jpeg && luciole::imageFailureOf(jpeg.error()) == ImageFailure::Unreadable);
    auto broken = jp2();
    broken.resize(100);
    const auto jp2Failure = luciole::decodeRasterImage(broken, 64, kBudget, nullptr, "image/jp2");
    TEST_CHECK(!jp2Failure && luciole::imageFailureOf(jp2Failure.error()) == ImageFailure::Unreadable);
    // More pixels than the budget: too large, whichever decoder reads the type.
    const auto large = luciole::decodeRasterImage(jp2(), 64, 100, nullptr, "image/jp2");
    TEST_CHECK(!large && luciole::imageFailureOf(large.error()) == ImageFailure::TooLarge);
    const auto messageKinds = {
        luciole::imageFailureMessage(ImageFailure::Unsupported, "x"),
        luciole::imageFailureMessage(ImageFailure::TooLarge, "x"),
        luciole::imageFailureMessage(ImageFailure::Unreadable, "x")
    };
    for (const auto& message : messageKinds) {
      TEST_CHECK(message.ends_with("x"));
    }
    TEST_CHECK(luciole::imageFailureOf("unsupported: x") == ImageFailure::Unsupported);
    TEST_CHECK(luciole::imageFailureOf("too large: x") == ImageFailure::TooLarge);
    TEST_CHECK(luciole::imageFailureOf("anything else") == ImageFailure::Unreadable);
    TEST_CHECK(luciole::imageFailureOf("") == ImageFailure::Unreadable);
  }
} // namespace

int main() {
  formatsOnlyTheSystemLoadersKnow();
  failuresSayWhy();
  std::println("raster-decode-formats: all checks passed");
  return 0;
}
