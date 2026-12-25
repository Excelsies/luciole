#pragma once

#include "model/thumbnail_options.h"
#include "render/core/image_decoder.h"

#include <cstddef>
#include <gio/gio.h>
#include <string_view>

namespace luciole {
  inline constexpr std::string_view kVideoThumbnailVersion = "5";
  // Video browsing thumbnails prefer an embedded cover, else a sampled frame, and optionally decorate either with the
  // system filmstrip helper; previews retain clean pictures.
  // `variant` carries the theme colors of a font sheet (fontSheetVariant).
  std::expected<LoadedImageFile, std::string> renderThumbnailProvider(
      int sourceFd, const std::string& mime, int side, const ThumbnailOptions& options, GCancellable* cancellable,
      ThumbnailPurpose purpose = ThumbnailPurpose::Preview, std::string_view variant = {}
  );
  // The encoded video preview frames kept for selecting the same file again (at most a few MiB): dropped with the
  // service's caches.
  void clearPreviewFrames();
  std::size_t previewFrameBytes();
} // namespace luciole
