#pragma once

#include "render/core/image_decoder.h"

#include <cstdint>
#include <expected>
#include <gio/gio.h>
#include <string>
#include <string_view>

namespace luciole {
  // Whether `mime` names a ZIP archive that holds a merged picture: OpenRaster and Krita.
  bool isZipPictureType(std::string_view mime);

  // Decodes the merged picture of the ZIP archive open at `fd` (a regular file), scaled to fit `target`. The archive
  // is untrusted: it is read within the limits of zip_members.h and only in the thumbnail helper.
  std::expected<LoadedImageFile, std::string>
  decodeZipPicture(int fd, int target, std::uint64_t maxPixels, GCancellable* cancellable);
} // namespace luciole
