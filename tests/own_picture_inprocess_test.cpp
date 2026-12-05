#include "imaging/pixbuf_image_decoder.h"
#include "own_picture_support.h"

#include <filesystem>
#include <fstream>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <optional>
#include <print>

// The application's own readers run in the thumbnail helper only. The decoder the application installs for icons and
// the interface's pictures, and decodeRasterImage without the helper flag, give an own-format file the answer the
// system loaders give: an error for a type none lists, GdkPixbuf's own result for XBM.
namespace {
  using namespace luciole::test::own;

  Bytes farbfeld() {
    Bytes out;
    put(out, "farbfeld");
    be32(out, 2);
    be32(out, 1);
    for (const std::uint8_t byte : {0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF, 0, 0, 0xFF, 0xFF}) {
      out.push_back(byte);
    }
    return out;
  }

  Bytes xbm(std::string_view form) {
    const std::string text =
        "#define t_width 8\n#define t_height 2\n" + std::string(form) + " t_bits[] = {\n 0x01, 0x80 };\n";
    return {text.begin(), text.end()};
  }

  // What GdkPixbuf's loader for the type does with the bytes, asked directly.
  std::optional<std::pair<int, int>> loaderSize(const Bytes& bytes, const char* type) {
    GError* error = nullptr;
    GdkPixbufLoader* loader = gdk_pixbuf_loader_new_with_mime_type(type, &error);
    std::optional<std::pair<int, int>> size;
    if (loader != nullptr) {
      const bool written = gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr);
      const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
      if (auto* pixbuf = gdk_pixbuf_loader_get_pixbuf(loader); written && closed && pixbuf != nullptr) {
        size = {gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf)};
      }
      g_object_unref(loader);
    }
    g_clear_error(&error);
    return size;
  }

  void aTypeNoSystemLoaderListsIsAnError() {
    const auto bytes = farbfeld();
    const auto outside = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, "image/x-farbfeld");
    TEST_CHECK(!outside);
    TEST_CHECK(outside.error().starts_with("GdkPixbuf: "));
    const auto inside = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, "image/x-farbfeld", true);
    TEST_CHECK(inside.has_value() && inside->sourceWidth == 2 && inside->sourceHeight == 1);
  }

  void xbmGetsTheLoadersAnswerOutsideTheHelper() {
    for (const auto* form : {"static unsigned char", "static const unsigned char", "static const char"}) {
      const auto bytes = xbm(form);
      const auto expected = loaderSize(bytes, "image/x-xbitmap");
      const auto outside = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, "image/x-xbitmap");
      if (outside.has_value() != expected.has_value()) {
        std::println(stderr, "{}: the loader says {}, the decoder {}", form, expected.has_value(), outside.has_value());
      }
      TEST_CHECK(outside.has_value() == expected.has_value());
      if (expected) {
        TEST_CHECK(outside->sourceWidth == expected->first && outside->sourceHeight == expected->second);
      }
      const auto inside = luciole::decodeRasterImage(bytes, 64, kBudget, nullptr, "image/x-xbitmap", true);
      TEST_CHECK(inside.has_value() && inside->sourceWidth == 8 && inside->sourceHeight == 2);
    }
  }

  // The installed decoder types the bytes itself and never reaches an own reader.
  void theInstalledDecoderLeavesOwnFormatsAlone() {
    luciole::installPixbufImageDecoder();
    const auto bytes = farbfeld();
    TEST_CHECK(!::decodeRasterImage(bytes.data(), bytes.size()));
    const auto path = std::filesystem::temp_directory_path() / "own-picture-inprocess.ff";
    {
      std::ofstream out(path, std::ios::binary);
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    const auto loaded = ::loadImageFile(path.string(), 64);
    std::filesystem::remove(path);
    TEST_CHECK(!loaded);
  }
} // namespace

int main() {
  aTypeNoSystemLoaderListsIsAnError();
  xbmGetsTheLoadersAnswerOutsideTheHelper();
  theInstalledDecoderLeavesOwnFormatsAlone();
  std::println("own-picture-inprocess: all checks passed");
  return 0;
}
