#include "imaging/raster_decoder.h"

#include "fs/gio_ptr.h"
#include "imaging/glycin_image_decoder.h"
#include "imaging/image_failure.h"
#include "imaging/image_limits.h"
#include "imaging/own_picture.h"
#include "render/core/image_orientation.h"
#include "render/core/image_resize.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stb/stb_image_resize2.h>

namespace {
  struct DecodeSize {
    std::uint64_t maxPixels;
    bool rejected = false;
    int width = 0, height = 0;
  };
  void sizePrepared(GdkPixbufLoader* loader, int width, int height, gpointer data) {
    auto& state = *static_cast<DecodeSize*>(data);
    state.width = width;
    state.height = height;
    state.rejected = width <= 0 || height <= 0 || static_cast<std::uint64_t>(width) * height > state.maxPixels;
    // The loader hands back the full picture and fitRasterPixels shrinks it with the app's resizer; asking the loader
    // to scale (gdk_pixbuf_scale_simple, bilinear) is slower and softer. A refused picture is cut to one pixel, so
    // nothing large is decoded for it.
    if (state.rejected) {
      gdk_pixbuf_loader_set_size(loader, 1, 1);
    }
  }

  // Whether GdkPixbuf says it has no loader for the type.
  bool noLoaderFor(const GError* error) {
    return error != nullptr && error->domain == GDK_PIXBUF_ERROR && error->code == GDK_PIXBUF_ERROR_UNKNOWN_TYPE;
  }

  // True when the fourth byte of every pixel is 255. The bytes of a pixel are ANDed as one word, which the compiler
  // turns into vector code (about 2 ms for 12 MP); a row that is not opaque ends the scan.
  bool isOpaque(const std::uint8_t* pixels, int width, int height, int stride) {
    for (int y = 0; y < height; ++y) {
      const auto* row = pixels + static_cast<std::size_t>(y) * stride;
      std::uint32_t all = ~0U;
      for (int x = 0; x < width; ++x) {
        std::uint32_t word = 0;
        std::memcpy(&word, row + static_cast<std::size_t>(x) * 4U, sizeof(word));
        all &= word;
      }
      std::array<std::uint8_t, 4> bytes{};
      std::memcpy(bytes.data(), &all, sizeof(all));
      if (bytes[3] != 255) {
        return false;
      }
    }
    return true;
  }

  // Shrinks rows that lie `stride` bytes apart to RGBA straight from the pixbuf; a packed copy of a large picture would
  // double the helper's peak memory. The filter is stb's default (Mitchell when shrinking) on the stored values, which
  // keeps the brightness of stripes, thin lines and small text.
  std::vector<std::uint8_t> resizeRows(
      const std::uint8_t* pixels, int width, int height, int stride, ResizeSourceLayout layout, ImageExtent target
  ) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(target.width) * target.height * 4U);
    const bool packedRgb = layout == ResizeSourceLayout::Rgb;
    const auto stbLayout = packedRgb ? STBIR_RGB : (layout == ResizeSourceLayout::Rgba ? STBIR_RGBA : STBIR_RGBA_PM);
    STBIR_RESIZE resize;
    stbir_resize_init(
        &resize, pixels, width, height, stride, out.data(), target.width, target.height, 0, stbLayout, STBIR_TYPE_UINT8
    );
    if (stbir_resize_extended(&resize) == 0) {
      return {};
    }
    if (packedRgb) {
      // Packed RGB was written at the front of the allocation; spread it to four bytes a pixel from the back.
      for (std::size_t end = out.size() / 4U; end > 0; --end) {
        const std::size_t from = (end - 1U) * 3U, to = (end - 1U) * 4U;
        const std::array<std::uint8_t, 3> color{out[from], out[from + 1U], out[from + 2U]};
        std::ranges::copy(color, out.begin() + static_cast<std::ptrdiff_t>(to));
        out[to + 3U] = 255;
      }
    } else if (layout == ResizeSourceLayout::Rgbx) {
      for (std::size_t i = 3; i < out.size(); i += 4U) {
        out[i] = 255;
      }
    }
    return out;
  }
} // namespace

std::expected<std::vector<std::uint8_t>, std::string> luciole::readEncodedImageFile(const std::string& path) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(path, error)) {
    return std::unexpected("image path is not a regular file");
  }
  const auto length = std::filesystem::file_size(path, error);
  if (error || length == 0 || length > kMaxEncodedImageBytes) {
    return std::unexpected("encoded image exceeds its budget");
  }
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
  std::ifstream stream(path, std::ios::binary);
  if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
    return std::unexpected("cannot read image file");
  }
  return bytes;
}

std::expected<LoadedImageFile, std::string> luciole::decodeRasterImage(
    std::span<const std::uint8_t> bytes, int target, std::uint64_t maxPixels, GCancellable* cancellable,
    std::string_view contentType, bool inHelper
) {
  if (bytes.empty() || target < 1 || target > kMaxImageSide || !maxPixels) {
    return std::unexpected("invalid image decode input");
  }
  if (g_cancellable_is_cancelled(cancellable)) {
    return std::unexpected("image decode cancelled");
  }
  const GString guessed(
      contentType.empty()
          ? g_content_type_guess(nullptr, bytes.data(), std::min<std::size_t>(bytes.size(), 4096), nullptr)
          : nullptr
  );
  const std::string mime(contentType.empty() ? (guessed ? guessed.get() : "") : contentType);
  // Select an explicit raster loader before handing it bytes. SVG resource loading stays excluded.
  if (!mime.starts_with("image/") || mime.starts_with("image/svg")) {
    return std::unexpected("no supported raster decoder");
  }
  if (auto own = inHelper ? decodeOwnPicture(bytes, mime, target, maxPixels) : std::nullopt) {
    return std::move(*own);
  }
  GError* setupError = nullptr;
  const GioPtr<GdkPixbufLoader> loader(gdk_pixbuf_loader_new_with_mime_type(mime.c_str(), &setupError));
  if (!loader) {
    const std::string message = setupError ? setupError->message : "no image loader installed";
    const bool unlisted = noLoaderFor(setupError);
    g_clear_error(&setupError);
    // GdkPixbuf lists fewer types than the glycin loaders read, and some under other names: those go to glycin.
    return unlisted && inHelper ? decodeGlycinImage(bytes, target, maxPixels)
                                : std::unexpected("GdkPixbuf: " + message); // check-i18n:ignore-line
  }
  DecodeSize state{maxPixels};
  g_signal_connect(loader.get(), "size-prepared", G_CALLBACK(sizePrepared), &state);
  GError* error = nullptr;
  bool ok = true;
  for (std::size_t offset = 0; offset < bytes.size(); offset += 65536) {
    if (g_cancellable_is_cancelled(cancellable) || state.rejected) {
      ok = false;
      break;
    }
    const auto count = std::min<std::size_t>(65536, bytes.size() - offset);
    if (!gdk_pixbuf_loader_write(loader.get(), bytes.data() + offset, count, &error)) {
      ok = false;
      break;
    }
    if (auto* format = gdk_pixbuf_loader_get_format(loader.get())) {
      const GString name(gdk_pixbuf_format_get_name(format));
      if (name && std::strcmp(name.get(), "svg") == 0) {
        ok = false;
        break;
      }
    }
  }
  std::string failure;
  if (error) {
    failure = error->message;
    g_clear_error(&error);
  }
  if (!gdk_pixbuf_loader_close(loader.get(), &error)) {
    ok = false;
  }
  if (error) {
    if (failure.empty()) {
      failure = error->message;
    }
    g_clear_error(&error);
  }
  auto* pixbuf = gdk_pixbuf_loader_get_pixbuf(loader.get());
  if (g_cancellable_is_cancelled(cancellable)) {
    return std::unexpected("image decode cancelled");
  }
  if (state.rejected) {
    return std::unexpected(imageFailureMessage(ImageFailure::TooLarge, "image exceeds source pixel limit"));
  }
  if (!ok || !pixbuf) {
    auto detail = failure.empty() ? "GdkPixbuf returned no pixels" : "GdkPixbuf: " + failure; // check-i18n:ignore-line
    // A loader that says it is out of memory ran out of the memory it was given: that is the picture's size, though
    // some loaders say it before the picture's size is known. A loader process that dies with an i/o error on a picture
    // that takes more than half the budget did the same. Any other failure is damage.
    const bool heavy = failure.contains("out of memory")
        || (failure.contains("i/o error")
            && static_cast<std::uint64_t>(std::max(state.width, 0))
                    * static_cast<std::uint64_t>(std::max(state.height, 0))
                > maxPixels / 2);
    return std::unexpected(heavy ? imageFailureMessage(ImageFailure::TooLarge, detail) : detail);
  }
  if (state.width < 1 || state.height < 1) {
    return std::unexpected("image decoder supplied no source dimensions");
  }
  auto image = fitRasterPixels(pixbuf, target, maxPixels);
  if (!image) {
    return image;
  }
  image->sourceWidth = state.width;
  image->sourceHeight = state.height;
  auto orientation = exifOrientation(bytes.data(), bytes.size());
  if (const char* option = gdk_pixbuf_get_option(pixbuf, "orientation")) {
    const std::string_view value(option);
    unsigned parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec == std::errc{} && result.ptr == value.data() + value.size() && parsed >= 1 && parsed <= 8) {
      orientation = static_cast<ImageOrientation>(parsed);
    }
  }
  applyImageOrientation(image->rgba, image->width, image->height, orientation);
  if (orientation == ImageOrientation::Transpose
      || orientation == ImageOrientation::Rotate90
      || orientation == ImageOrientation::Transverse
      || orientation == ImageOrientation::Rotate270) {
    std::swap(image->sourceWidth, image->sourceHeight);
  }
  return image;
}

std::expected<LoadedImageFile, std::string>
luciole::fitRasterPixels(GdkPixbuf* pixbuf, int target, std::uint64_t maxPixels) {
  if (!pixbuf || target < 1 || target > kMaxImageSide) {
    return std::unexpected("invalid decoded pixels");
  }
  const int width = gdk_pixbuf_get_width(pixbuf), height = gdk_pixbuf_get_height(pixbuf);
  if (width < 1
      || height < 1
      || static_cast<std::uint64_t>(width) * height > maxPixels
      || gdk_pixbuf_get_bits_per_sample(pixbuf) != 8) {
    return std::unexpected(imageFailureMessage(ImageFailure::TooLarge, "image exceeds decoded pixel limits"));
  }
  const int channels = gdk_pixbuf_get_n_channels(pixbuf), stride = gdk_pixbuf_get_rowstride(pixbuf);
  if (channels != 3 && channels != 4) {
    return std::unexpected("unsupported image channels");
  }
  const auto* pixels = gdk_pixbuf_read_pixels(pixbuf);
  const auto fitted = fitImageWithin(width, height, target, target);
  if (fitted.width != width || fitted.height != height) {
    // Most PNG pictures with an alpha channel have it at 255 everywhere; they are shrunk as opaque, which skips the
    // alpha weighting and gives the colors the same picture without the channel would.
    const auto layout = channels == 3             ? ResizeSourceLayout::Rgb
        : isOpaque(pixels, width, height, stride) ? ResizeSourceLayout::Rgbx
                                                  : ResizeSourceLayout::Rgba;
    auto resized = resizeRows(pixels, width, height, stride, layout, fitted);
    if (resized.empty()) {
      return std::unexpected("cannot scale decoded image");
    }
    return LoadedImageFile{
        .rgba = std::move(resized), .width = fitted.width, .height = fitted.height, .sourceWidth = 0, .sourceHeight = 0
    };
  }
  LoadedImageFile image{
      .rgba = std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4),
      .width = width,
      .height = height,
      .sourceWidth = 0,
      .sourceHeight = 0
  };
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const auto source = static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * channels;
      const auto dest = (static_cast<std::size_t>(y) * width + x) * 4;
      for (int c = 0; c < 3; ++c) {
        image.rgba[dest + c] = pixels[source + c];
      }
      image.rgba[dest + 3] = channels == 4 ? pixels[source + 3] : 255;
    }
  }
  return image;
}
