#include "thumbnails/zip_picture.h"

#include "imaging/image_failure.h"
#include "imaging/image_limits.h"
#include "imaging/raster_decoder.h"
#include "thumbnails/zip_members.h"

#include <algorithm>
#include <array>
#include <unistd.h>

namespace luciole {
  namespace {
    constexpr std::string_view kTypeMember = "mimetype";
    constexpr std::string_view kPictureMember = "mergedimage.png";
    constexpr std::array<std::string_view, 2> kPictureTypes{"image/openraster", "application/x-krita"};

    std::string failure(ZipMemberError error) {
      switch (error) {
      case ZipMemberError::MemberTooLarge:
      case ZipMemberError::TotalTooLarge:
        return imageFailureMessage(ImageFailure::TooLarge, "the archive holds more than a picture file may");
      case ZipMemberError::TooManyMembers:
        return imageFailureMessage(ImageFailure::TooLarge, "the archive holds too many files");
      case ZipMemberError::Unreadable:
      case ZipMemberError::DuplicateName:
        break;
      }
      return "the archive is damaged or not a ZIP archive";
    }
  } // namespace

  bool isZipPictureType(std::string_view mime) { return mime == "image/openraster" || mime == "image/x-krita"; }

  std::expected<LoadedImageFile, std::string>
  decodeZipPicture(int fd, int target, std::uint64_t maxPixels, GCancellable* cancellable) {
    if (::lseek(fd, 0, SEEK_SET) != 0) {
      return std::unexpected("cannot read the archive from its start");
    }
    const ZipMemberLimits limits{
        .maxMemberBytes = kMaxEncodedImageBytes, .maxTotalBytes = kMaxEncodedImageBytes + 1024, .maxMembers = 10'000
    };
    const auto members =
        readZipMembers(fd, [](std::string_view name) { return name == kTypeMember || name == kPictureMember; }, limits);
    if (!members) {
      return std::unexpected(failure(members.error()));
    }
    const auto* type = members->find(kTypeMember);
    if (type == nullptr || std::ranges::find(kPictureTypes, *type) == kPictureTypes.end()) {
      return std::unexpected("the archive is not an OpenRaster or Krita picture");
    }
    const auto* merged = members->find(kPictureMember);
    if (merged == nullptr) {
      return std::unexpected("the archive holds no merged picture");
    }
    return decodeRasterImage(
        {reinterpret_cast<const std::uint8_t*>(merged->data()), merged->size()}, target, maxPixels, cancellable,
        "image/png"
    );
  }
} // namespace luciole
