#include "imaging/image_failure.h"

#include <array>

namespace luciole {
  namespace {
    constexpr std::array<std::string_view, 3> kLeadIns{"unsupported: ", "too large: ", "timed out: "};
    constexpr std::array kKinds{ImageFailure::Unsupported, ImageFailure::TooLarge, ImageFailure::TimedOut};
  } // namespace

  std::string imageFailureMessage(ImageFailure kind, std::string_view detail) {
    std::string message;
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
      if (kKinds[i] == kind) {
        message = kLeadIns[i];
      }
    }
    message += detail;
    return message;
  }

  ImageFailure imageFailureOf(std::string_view message) {
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
      if (message.starts_with(kLeadIns[i])) {
        return kKinds[i];
      }
    }
    return ImageFailure::Unreadable;
  }
} // namespace luciole
