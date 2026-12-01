#include "imaging/glycin_image_decoder.h"

#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "imaging/image_failure.h"
#include "imaging/raster_decoder.h"

#include <algorithm>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glycin.h>
#include <string_view>

namespace luciole {
  namespace {
    // The first line of the loader's error, at most 240 bytes; loaders can append whole configurations.
    std::string firstLine(const GErrorPtr& error) {
      constexpr std::size_t kLongest = 240;
      const std::string_view text =
          error != nullptr && error->message != nullptr ? std::string_view(error->message) : std::string_view{};
      return std::string(text.substr(0, std::min({text.find('\n'), kLongest, text.size()})));
    }

    std::string loaderFailure(const GErrorPtr& error) {
      const bool unknown =
          error != nullptr && g_error_matches(error.get(), GLY_LOADER_ERROR, GLY_LOADER_ERROR_UNKNOWN_IMAGE_FORMAT);
      return imageFailureMessage(unknown ? ImageFailure::Unsupported : ImageFailure::Unreadable, firstLine(error));
    }
  } // namespace

  std::expected<LoadedImageFile, std::string>
  decodeGlycinImage(std::span<const std::uint8_t> bytes, int target, std::uint64_t maxPixels) {
    if (bytes.empty()) {
      return std::unexpected("invalid image decode input");
    }
    const std::unique_ptr<GBytes, decltype(&g_bytes_unref)> source(
        g_bytes_new_static(bytes.data(), bytes.size()), &g_bytes_unref
    );
    const GioPtr<GlyLoader> loader(gly_loader_new_for_bytes(source.get()));
    gly_loader_set_accepted_memory_formats(loader.get(), GLY_MEMORY_SELECTION_R8G8B8A8);
    GError* raised = nullptr;
    const GioPtr<GlyImage> image(gly_loader_load(loader.get(), &raised));
    GErrorPtr error(raised);
    if (image == nullptr) {
      return std::unexpected(loaderFailure(error));
    }
    const auto width = gly_image_get_width(image.get());
    const auto height = gly_image_get_height(image.get());
    if (width == 0 || height == 0 || static_cast<std::uint64_t>(width) * height > maxPixels) {
      return std::unexpected(
          imageFailureMessage(ImageFailure::TooLarge, "the picture has more pixels than are decoded")
      );
    }
    raised = nullptr;
    const GioPtr<GlyFrame> frame(gly_image_next_frame(image.get(), &raised));
    error.reset(raised);
    if (frame == nullptr) {
      return std::unexpected(loaderFailure(error));
    }
    const auto frameWidth = gly_frame_get_width(frame.get());
    const auto frameHeight = gly_frame_get_height(frame.get());
    const auto stride = gly_frame_get_stride(frame.get());
    gsize size = 0;
    GBytes* pixels = gly_frame_get_buf_bytes(frame.get());
    if (pixels != nullptr) {
      (void)g_bytes_get_data(pixels, &size);
    }
    if (pixels == nullptr
        || gly_frame_get_memory_format(frame.get()) != GLY_MEMORY_R8G8B8A8
        || frameWidth == 0
        || frameHeight == 0
        || static_cast<std::uint64_t>(frameWidth) * frameHeight > maxPixels
        || stride < frameWidth * 4U
        || size < static_cast<gsize>(stride) * (frameHeight - 1U) + frameWidth * 4U) {
      return std::unexpected(i18n::tr("imaging.animation-frames.frame-is-malformed"));
    }
    const GioPtr<GdkPixbuf> pixbuf(gdk_pixbuf_new_from_bytes(
        pixels, GDK_COLORSPACE_RGB, TRUE, 8, static_cast<int>(frameWidth), static_cast<int>(frameHeight),
        static_cast<int>(stride)
    ));
    if (pixbuf == nullptr) {
      return std::unexpected(i18n::tr("imaging.animation-frames.frame-is-malformed"));
    }
    auto fitted = fitRasterPixels(pixbuf.get(), target, maxPixels);
    if (fitted) {
      fitted->sourceWidth = static_cast<int>(frameWidth);
      fitted->sourceHeight = static_cast<int>(frameHeight);
    }
    return fitted;
  }
} // namespace luciole
