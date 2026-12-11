#include "thumbnails/named_picture_head.h"

#include "imaging/content_signature.h"

#include <array>
#include <unistd.h>

namespace luciole {
  bool namedPictureHeadFits(int fd, std::string_view systemType, std::string_view pictureType) {
    if (systemType != "text/plain" || !pictureType.starts_with("image/")) {
      return true;
    }
    std::array<char, kContentHeadBytes> head;
    const auto count = ::pread(fd, head.data(), head.size(), 0);
    if (count <= 0) {
      return false;
    }
    const auto found = detectOwnPicture({head.data(), static_cast<std::size_t>(count)});
    return found && found->mime == pictureType;
  }
} // namespace luciole
