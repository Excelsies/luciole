#include "thumbnails/named_picture_head.h"

#include "imaging/content_signature.h"
#include "imaging/image_failure.h"
#include "imaging/own_picture_type.h"

#include <array>
#include <cerrno>
#include <cstring>
#include <unistd.h>

namespace luciole {
  std::expected<bool, std::string>
  namedPictureHeadFits(int fd, std::string_view systemType, std::string_view fileName, std::string_view pictureType) {
    const bool unsure = systemType == "text/plain" || namedOnlyWithSignature(systemType, fileName) == pictureType;
    if (!unsure || !pictureType.starts_with("image/")) {
      return true;
    }
    std::array<char, kContentHeadBytes> head;
    std::size_t have = 0;
    // Each pass reads at least a byte or ends the loop, except an interrupted read, which repeats at most once per
    // byte.
    for (std::size_t attempts = 0; have < head.size() && attempts < head.size(); ++attempts) {
      const auto count = ::pread(fd, head.data() + have, head.size() - have, static_cast<off_t>(have));
      if (count == 0) {
        break;
      }
      if (count < 0) {
        if (errno == EINTR) {
          continue;
        }
        return std::unexpected(imageFailureMessage(ImageFailure::Unreadable, std::strerror(errno)));
      }
      have += static_cast<std::size_t>(count);
    }
    const auto found = detectOwnPicture({head.data(), have});
    return found && found->mime == pictureType;
  }
} // namespace luciole
