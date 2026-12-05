#include "magick_psd.h"
#include "magick_support.h"
#include "thumbnails/thumbnail_worker.h"

#include <cstdlib>
#include <span>
#include <string_view>

// Photoshop files with layers and large canvases through the real helper, Bubblewrap and `magick`: the merged image is
// what shows, however many layers the file holds, and a picture past what the sandbox may decode says it is too large.
namespace {
  using namespace luciole::test::magick;
  using luciole::ImageFailure;
  using luciole::test::table::TemporaryFolder;

  constexpr std::string_view kPsd = "image/vnd.adobe.photoshop";

  std::expected<LoadedImageFile, std::string> readPsd(
      const TemporaryFolder& folder, std::uint32_t width, std::uint32_t height, int layers, int bits = 8,
      int channels = 3
  ) {
    const auto path = folder.path() / "file.psd";
    writeBytes(path, layeredPsd(width, height, layers, bits, channels));
    return render(path, kPsd);
  }

  void expectMerged(const LoadedImageFile& image) {
    TEST_CHECK(image.rgba.size() == static_cast<std::size_t>(image.width * image.height * 4));
    for (std::size_t pixel = 0; pixel < image.rgba.size(); pixel += 4) {
      for (std::size_t c = 0; c < 4; ++c) {
        TEST_CHECK(std::abs(image.rgba[pixel + c] - kMergedColor[c]) <= 1);
      }
    }
  }

  void theMergedImageOfAFileWithLayers(const TemporaryFolder& folder) {
    for (const int layers : {1, 8, 9, 12, 200}) {
      const auto image = readPsd(folder, 6, 4, layers);
      if (!image) {
        std::println(stderr, "{} layers: {}", layers, image.error());
      }
      TEST_CHECK(image.has_value());
      TEST_CHECK(image->width == 6 && image->height == 4 && image->sourceWidth == 6 && image->sourceHeight == 4);
      expectMerged(*image);
    }
    // As many layers as Photoshop makes, then more than the sandbox counts.
    const auto many = readPsd(folder, 2, 2, 5000);
    TEST_CHECK(many.has_value());
    expectMerged(*many);
    const auto tooMany = readPsd(folder, 2, 2, 9000);
    TEST_CHECK(!tooMany && luciole::imageFailureOf(tooMany.error()) == ImageFailure::TooLarge);
  }

  void aLargeCanvasWithManyLayers(const TemporaryFolder& folder) {
    const auto started = std::chrono::steady_clock::now();
    const auto image = readPsd(folder, 4000, 3000, 12);
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    TEST_CHECK(image->width == 64 && image->height == 48);
    TEST_CHECK(image->sourceWidth == 4000 && image->sourceHeight == 3000);
    expectMerged(*image);
    TEST_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(5));
  }

  // The most the sandbox decodes: about 22 megapixels of color at 8 or 16 bits, about 9 with an alpha channel.
  void theCeilingOfAFlatPicture(const TemporaryFolder& folder) {
    for (const int bits : {8, 16}) {
      const auto fits = readPsd(folder, 5000, 4000, 0, bits);
      TEST_CHECK(fits.has_value());
      TEST_CHECK(fits && fits->sourceWidth == 5000 && fits->sourceHeight == 4000);
      const auto past = readPsd(folder, 5600, 4400, 0, bits);
      TEST_CHECK(!past && luciole::imageFailureOf(past.error()) == ImageFailure::TooLarge);
    }
    const auto alpha = readPsd(folder, 3000, 3000, 0, 8, 4);
    TEST_CHECK(alpha.has_value());
    const auto alphaPast = readPsd(folder, 3600, 3000, 0, 8, 4);
    TEST_CHECK(!alphaPast && luciole::imageFailureOf(alphaPast.error()) == ImageFailure::TooLarge);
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
  if (!toolsWork()) {
    std::println("magick-psd: skipped, ImageMagick and a working Bubblewrap are needed");
    return kSkipped;
  }
  const TemporaryFolder folder;
  theMergedImageOfAFileWithLayers(folder);
  aLargeCanvasWithManyLayers(folder);
  theCeilingOfAFlatPicture(folder);
  std::println("magick-psd: all checks passed");
  return 0;
}
