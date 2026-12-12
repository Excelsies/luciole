#include "imaging/image_failure.h"
#include "imaging/raster_decoder.h"
#include "picture_samples.h"
#include "test_check.h"

#include <array>
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Raster formats the installed loaders read although GdkPixbuf lists no loader for their type, and what a picture
// that cannot be decoded says of why.
namespace {
  using luciole::ImageFailure;
  using namespace luciole::test::pictures;

  constexpr std::uint64_t kBudget = 1'000'000;

  void decodes(const Bytes& bytes, std::string_view type, int width, int height) {
    const auto image = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, type, true);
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
    const auto blue = luciole::decodeRasterImage(jp2(), 64, kBudget, nullptr, "image/jp2", true);
    TEST_CHECK(blue && blue->rgba[2] > blue->rgba[0] && blue->rgba[3] == 255);
  }

  // The application's own decoding never reaches glycin: a type GdkPixbuf has no loader for fails there.
  void theApplicationDoesNotUseGlycin() {
    for (const auto& [bytes, type] :
         {std::pair{dds(), "image/vnd.ms-dds"}, std::pair{radiance(), "image/vnd.radiance"},
          std::pair{jp2(), "image/jp2"}}) {
      const auto image = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, type);
      TEST_CHECK(!image && image.error().starts_with("GdkPixbuf:"));
    }
  }

  void failuresSayWhy() {
    // No loader anywhere for the type: unsupported.
    const auto psd = luciole::decodeRasterImage(
        text("8BPS\x00\x01 not a real file"), 64, kBudget, nullptr, "image/vnd.adobe.photoshop", true
    );
    TEST_CHECK(!psd && luciole::imageFailureOf(psd.error()) == ImageFailure::Unsupported);
    const auto unknown =
        luciole::decodeRasterImage(text("no loader for this"), 64, kBudget, nullptr, "image/x-no-such-format", true);
    TEST_CHECK(!unknown && luciole::imageFailureOf(unknown.error()) == ImageFailure::Unsupported);
    // A loader that refuses the bytes: unreadable, in both decoders. A type GdkPixbuf has a loader for, with bytes it
    // does not recognize, is a damaged picture, not an unsupported format.
    const auto damaged = luciole::decodeRasterImage(text("not an image"), 64, kBudget, nullptr, "image/png");
    TEST_CHECK(!damaged && luciole::imageFailureOf(damaged.error()) == ImageFailure::Unreadable);
    TEST_CHECK(damaged.error().contains("GdkPixbuf"));
    const auto jpeg = luciole::decodeRasterImage(
        text("\xFF\xD8\xFF\xE0 garbage after the marker"), 64, kBudget, nullptr, "image/jpeg"
    );
    TEST_CHECK(!jpeg && luciole::imageFailureOf(jpeg.error()) == ImageFailure::Unreadable);
    auto broken = jp2();
    broken.resize(100);
    const auto jp2Failure = luciole::decodeRasterImage(broken, 64, kBudget, nullptr, "image/jp2", true);
    TEST_CHECK(!jp2Failure && luciole::imageFailureOf(jp2Failure.error()) == ImageFailure::Unreadable);
    // More pixels than the budget: too large, whichever decoder reads the type.
    const auto large = luciole::decodeRasterImage(jp2(), 64, 100, nullptr, "image/jp2", true);
    TEST_CHECK(!large && luciole::imageFailureOf(large.error()) == ImageFailure::TooLarge);
    // A damaged picture that takes most of the budget is damaged, not too large.
    Bytes cut{'B', 'M'};
    put32(cut, 54 + 30000);
    put32(cut, 0);
    put32(cut, 54);
    put32(cut, 40);
    put32(cut, 100);
    put32(cut, 100);
    cut.insert(cut.end(), {1, 0, 24, 0});
    for (int i = 0; i < 6; ++i) {
      put32(cut, 0);
    }
    cut.resize(cut.size() + 90, 0x55); // a tenth of the pixels
    const auto heavy = luciole::decodeRasterImage(cut, 64, 15'000, nullptr, "image/bmp");
    const auto light = luciole::decodeRasterImage(cut, 64, 1'000'000, nullptr, "image/bmp");
    TEST_CHECK(!heavy && luciole::imageFailureOf(heavy.error()) == ImageFailure::Unreadable);
    TEST_CHECK(!light || luciole::imageFailureOf(light.error()) == ImageFailure::Unreadable);
    const auto messageKinds = {
        luciole::imageFailureMessage(ImageFailure::Unsupported, "x"),
        luciole::imageFailureMessage(ImageFailure::TooLarge, "x"),
        luciole::imageFailureMessage(ImageFailure::Unreadable, "x")
    };
    for (const auto& message : messageKinds) {
      TEST_CHECK(message.ends_with('x'));
    }
    TEST_CHECK(luciole::imageFailureOf("unsupported: x") == ImageFailure::Unsupported);
    TEST_CHECK(luciole::imageFailureOf("too large: x") == ImageFailure::TooLarge);
    TEST_CHECK(luciole::imageFailureOf("timed out: x") == ImageFailure::TimedOut);
    TEST_CHECK(luciole::imageFailureOf("anything else") == ImageFailure::Unreadable);
    TEST_CHECK(luciole::imageFailureOf("") == ImageFailure::Unreadable);
  }

  // PBM, PGM and PPM, plain and raw, come through the system loader.
  void portableMapsStillRead() {
    const auto map = [](std::string_view header, const Bytes& body = {}) {
      Bytes out(header.begin(), header.end());
      out.insert(out.end(), body.begin(), body.end());
      return out;
    };
    const auto reads = [&](const Bytes& bytes, int width, const std::vector<std::uint8_t>& rgba) {
      const auto image = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, "image/x-portable-pixmap");
      TEST_CHECK(image && image->width == width && image->height == 1);
      TEST_CHECK(image && image->rgba == rgba);
    };
    const std::vector<std::uint8_t> blackWhite{0, 0, 0, 255, 255, 255, 255, 255};
    reads(map("P1\n2 1\n1 0\n"), 2, blackWhite);
    reads(map("P4\n2 1\n", {0x80}), 2, blackWhite);
    reads(map("P2\n2 1\n255\n0 255\n"), 2, blackWhite);
    reads(map("P5\n2 1\n255\n", {0, 255}), 2, blackWhite);
    const std::vector<std::uint8_t> colors{255, 0, 0, 255, 0, 0, 255, 255};
    reads(map("P3\n2 1\n255\n255 0 0 0 0 255\n"), 2, colors);
    reads(map("P6\n2 1\n255\n", {255, 0, 0, 0, 0, 255}), 2, colors);
  }
} // namespace

int main() {
  formatsOnlyTheSystemLoadersKnow();
  theApplicationDoesNotUseGlycin();
  failuresSayWhy();
  portableMapsStillRead();
  std::println("raster-decode-formats: all checks passed");
  return 0;
}
