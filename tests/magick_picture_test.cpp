#include "magick_support.h"
#include "thumbnails/thumbnail_worker.h"

#include <array>
#include <cstdlib>
#include <span>
#include <string_view>

// Pictures ImageMagick reads for the thumbnail helper: PSD, JNG, MIFF, PCD, PICT and CMYK TIFF, each through the real
// helper, Bubblewrap and `magick`.
namespace {
  using namespace luciole::test::magick;
  using luciole::ImageFailure;
  using luciole::test::table::TemporaryFolder;
  namespace fs = std::filesystem;

  // `magick` itself, trusted here, makes the files of the formats that are too long to write by hand.
  void makeWithMagick(const fs::path& pam, const fs::path& output, const std::string& spec) {
    const std::array<std::string, 3> arguments{"magick", pam.native(), spec};
    std::vector<char*> argv;
    for (const auto& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    gint status = 0;
    TEST_CHECK(g_spawn_sync(
        nullptr, argv.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &status, nullptr
    ));
    TEST_CHECK(g_spawn_check_wait_status(status, nullptr));
    TEST_CHECK(fs::exists(output));
  }

  // A PAM of `width` x `height`: the four quadrants are red, green, blue and yellow, muted so that Photo CD keeps them.
  own::Bytes quadrants(int width, int height) {
    own::Bytes out;
    own::put(out, std::format("P7\nWIDTH {}\nHEIGHT {}\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n", width, height));
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const bool right = x >= width / 2, bottom = y >= height / 2;
        const own::Pixel color = !right && !bottom ? own::Pixel{200, 60, 60, 255}
            : right && !bottom                     ? own::Pixel{60, 200, 60, 255}
            : !right                               ? own::Pixel{60, 60, 200, 255}
                                                   : own::Pixel{200, 200, 60, 255};
        out.insert(out.end(), color.begin(), color.begin() + 3);
      }
    }
    return out;
  }

  const std::uint8_t* at(const LoadedImageFile& image, int x, int y) {
    return &image.rgba[static_cast<std::size_t>(y * image.width + x) * 4];
  }

  // The center of each quadrant is its color within `tolerance`.
  void expectQuadrants(const LoadedImageFile& image, int tolerance) {
    constexpr std::array<std::array<int, 3>, 4> colors{{{200, 60, 60}, {60, 200, 60}, {60, 60, 200}, {200, 200, 60}}};
    for (int i = 0; i < 4; ++i) {
      const auto* pixel = at(image, (i % 2 ? 3 : 1) * image.width / 4, (i / 2 ? 3 : 1) * image.height / 4);
      for (std::size_t c = 0; c < 3; ++c) {
        if (std::abs(pixel[c] - colors[static_cast<std::size_t>(i)][c]) > tolerance) {
          std::println(stderr, "quadrant {} channel {}: {}", i, c, pixel[c]);
        }
        TEST_CHECK(std::abs(pixel[c] - colors[static_cast<std::size_t>(i)][c]) <= tolerance);
      }
    }
  }

  // The quadrants keep their hues: Photo CD stores colors on its own scale, which ImageMagick brightens, so the
  // channels are compared with each other and not with the colors that went in.
  void expectHues(const LoadedImageFile& image) {
    for (int i = 0; i < 4; ++i) {
      const auto* pixel = at(image, (i % 2 ? 3 : 1) * image.width / 4, (i / 2 ? 3 : 1) * image.height / 4);
      const int red = pixel[0], green = pixel[1], blue = pixel[2];
      constexpr int kGap = 100;
      switch (i) {
      case 0:
        TEST_CHECK(red > green + kGap && red > blue + kGap);
        break;
      case 1:
        TEST_CHECK(green > red + kGap && green > blue + kGap);
        break;
      case 2:
        TEST_CHECK(blue > red + kGap && blue > green + kGap);
        break;
      default:
        TEST_CHECK(red > blue + kGap && green > blue + kGap && std::abs(red - green) < 60);
      }
    }
  }

  // A TIFF, little endian, uncompressed: RGB at 8 bits a sample, or CMYK with an alpha sample at 16, which stands for
  // the test picture. The loaders read the first and refuse the second.
  own::Bytes tiff(bool cmyk) {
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

  void readsAFlatPsd(const TemporaryFolder& folder) {
    const auto path = folder.path() / "flat.psd";
    writeBytes(path, flatPsd());
    const auto image = render(path, "image/vnd.adobe.photoshop");
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    expectTestPicture(*image, 1);
    // The same file scaled down keeps the size it has.
    const auto small = render(path, "image/x-psd", 2);
    TEST_CHECK(small && small->width == 2 && small->sourceWidth == kWidth && small->sourceHeight == kHeight);
  }

  void readsAMiff(const TemporaryFolder& folder) {
    const auto path = folder.path() / "flat.miff";
    writeBytes(path, flatMiff());
    const auto image = render(path, "image/x-miff");
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    expectTestPicture(*image, 1);
  }

  // ImageMagick copies a comment of the file into the PAM it writes; a long one is no reason to refuse the picture.
  void readsAMiffWithALongComment(const TemporaryFolder& folder) {
    const auto flat = flatMiff();
    const std::string text(flat.begin(), flat.end());
    const auto at = text.find("depth=8\n") + 8;
    const std::string commented = text.substr(0, at) + "comment={" + std::string(5000, 'x') + "}\n" + text.substr(at);
    const auto path = folder.path() / "comment.miff";
    writeBytes(path, own::Bytes(commented.begin(), commented.end()));
    const auto image = render(path, "image/x-miff");
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    expectTestPicture(*image, 1);
  }

  void readsWhatMagickWrites(const TemporaryFolder& folder) {
    const auto pam = folder.path() / "in.pam";
    writeBytes(pam, quadrants(16, 16));
    const auto pict = folder.path() / "q.pict";
    makeWithMagick(pam, pict, "pict:" + pict.native());
    const auto picture = render(pict, "image/x-pict", 64);
    TEST_CHECK(picture.has_value());
    TEST_CHECK(picture->width == 16 && picture->height == 16 && picture->sourceWidth == 16);
    expectQuadrants(*picture, 2);
    const auto jng = folder.path() / "q.jng";
    makeWithMagick(pam, jng, "jng:" + jng.native());
    const auto jpegPart = render(jng, "image/x-jng", 64);
    TEST_CHECK(jpegPart.has_value());
    TEST_CHECK(jpegPart->width == 16 && jpegPart->height == 16);
    expectQuadrants(*jpegPart, 40);
    const auto big = folder.path() / "big.pam";
    writeBytes(big, quadrants(768, 512));
    const auto pcd = folder.path() / "q.pcd";
    makeWithMagick(big, pcd, "pcd:" + pcd.native());
    const auto photo = render(pcd, "image/x-photo-cd", 64);
    TEST_CHECK(photo.has_value());
    TEST_CHECK(photo->width == 64 && photo->height == 43 && photo->sourceWidth == 768 && photo->sourceHeight == 512);
    expectHues(*photo);
  }

  // A path with Bubblewrap, which the system loaders need, and no ImageMagick.
  void pathWithoutMagick(const TemporaryFolder& folder) {
    const auto bin = folder.path() / "only-bwrap";
    fs::create_directories(bin);
    const luciole::GString bwrap(g_find_program_in_path("bwrap"));
    TEST_CHECK(bwrap != nullptr);
    std::error_code error;
    fs::create_symlink(bwrap.get(), bin / "bwrap", error);
    TEST_CHECK(!error);
    TEST_CHECK(setenv("PATH", bin.c_str(), 1) == 0);
  }

  void readsACmykTiffOnlyAfterTheLoaderRefused(const TemporaryFolder& folder) {
    const auto cmyk = folder.path() / "cmyk.tif";
    writeBytes(cmyk, tiff(true));
    const auto image = render(cmyk, "image/tiff");
    if (!image) {
      std::println(stderr, "{}", image.error());
    }
    TEST_CHECK(image.has_value());
    expectTestPicture(*image, 2);
    // An RGB TIFF is the loader's: it is shown with no ImageMagick on the path at all.
    const auto rgb = folder.path() / "rgb.tif";
    writeBytes(rgb, tiff(false));
    pathWithoutMagick(folder);
    const auto plain = render(rgb, "image/tiff");
    // The CMYK one keeps the loader's own refusal, which says nothing of ImageMagick.
    const auto refused = render(cmyk, "image/tiff");
    TEST_CHECK(plain.has_value());
    expectTestPicture(*plain, 1);
    TEST_CHECK(!refused && luciole::imageFailureOf(refused.error()) == ImageFailure::Unreadable);
    TEST_CHECK(!refused.error().contains("ImageMagick"));
  }

  // A `magick` whose reading is a one-pixel picture whatever the file: where it is asked, the answer shows. Its
  // `-list policy` is the installed program's, so the check of the policy passes.
  fs::path fakeMagick(const TemporaryFolder& folder) {
    const auto bin = folder.path() / "fake-magick";
    fs::create_directories(bin);
    luciole::test::table::writeFile(
        bin / "magick",
        "#!/usr/bin/sh\nif [ \"$1\" = -list ]; then exec /usr/bin/magick \"$@\"; fi\n"
        "printf '1 1\\nP7\\nWIDTH 1\\nHEIGHT 1\\nDEPTH 4\\nMAXVAL 255\\nTUPLTYPE "
        "RGB_ALPHA\\nENDHDR\\n\\200\\100\\50\\377'\n"
    );
    TEST_CHECK(::chmod((bin / "magick").c_str(), 0755) == 0);
    const luciole::GString bwrap(g_find_program_in_path("bwrap"));
    TEST_CHECK(bwrap != nullptr);
    fs::create_symlink(bwrap.get(), bin / "bwrap");
    return bin;
  }

  // Only a TIFF the loader refused for a form it does not read goes to ImageMagick; damage, and bytes that are no TIFF,
  // keep the loader's answer.
  void onlyAnUnreadFormOfTiffIsRetried(const TemporaryFolder& folder) {
    const auto original = std::string(std::getenv("PATH"));
    TEST_CHECK(setenv("PATH", fakeMagick(folder).c_str(), 1) == 0);
    const auto cmyk = folder.path() / "retry.tif";
    writeBytes(cmyk, tiff(true));
    const auto shown = render(cmyk, "image/tiff");
    TEST_CHECK(shown && shown->width == 1 && shown->rgba[0] == 0x80);
    const auto whole = tiff(true), rgb = tiff(false);
    const std::array<std::pair<const char*, own::Bytes>, 4> cut{
        std::pair{"cmyk-cut", own::Bytes(whole.begin(), whole.begin() + 60)},
        std::pair{"rgb-cut", own::Bytes(rgb.begin(), rgb.begin() + 100)},
        std::pair{"header-only", own::Bytes{'I', 'I', 42, 0, 8, 0, 0, 0}},
        std::pair{"no-tiff", [] {
                    own::Bytes bytes;
                    own::put(bytes, "just some words, not a picture");
                    return bytes;
                  }()}
    };
    for (const auto& [name, bytes] : cut) {
      const auto path = folder.path() / (std::string(name) + ".tif");
      writeBytes(path, bytes);
      const auto image = render(path, "image/tiff");
      if (image) {
        std::println(stderr, "{} was retried", name);
      }
      TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::Unreadable);
    }
    TEST_CHECK(setenv("PATH", original.c_str(), 1) == 0);
  }

  // Run last: it removes the programs from the path of the helpers that follow.
  void saysWhatIsMissing(const TemporaryFolder& folder) {
    TEST_CHECK(setenv("PATH", "/nonexistent", 1) == 0);
    struct Case {
      const char* name;
      const char* type;
      own::Bytes bytes;
    };
    for (const auto& item :
         {Case{"a.psd", "image/vnd.adobe.photoshop", flatPsd()}, Case{"a.miff", "image/x-miff", flatMiff()}}) {
      const auto path = folder.path() / item.name;
      writeBytes(path, item.bytes);
      const auto image = render(path, item.type);
      TEST_CHECK(!image && luciole::imageFailureOf(image.error()) == ImageFailure::Unsupported);
      TEST_CHECK(image.error().contains("ImageMagick") && image.error().contains("Bubblewrap"));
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
  if (!toolsWork()) {
    std::println("magick-picture: skipped, ImageMagick and a working Bubblewrap are needed");
    return kSkipped;
  }
  const TemporaryFolder folder;
  readsAFlatPsd(folder);
  readsAMiff(folder);
  readsAMiffWithALongComment(folder);
  readsWhatMagickWrites(folder);
  readsACmykTiffOnlyAfterTheLoaderRefused(folder);
  onlyAnUnreadFormOfTiffIsRetried(folder);
  saysWhatIsMissing(folder);
  std::println("magick-picture: all checks passed");
  return 0;
}
