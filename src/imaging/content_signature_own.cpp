#include "imaging/content_signature.h"

// The signatures of the pictures that plain text, a binary type or a misleading name can hide: PAM, FITS and MIFF.
namespace luciole {
  namespace {
    using Head = std::string_view;

    constexpr DetectedContent kPam{
        "image/x-portable-arbitrarymap", ContentClass::Picture, "imaging.content-signature.pam-picture"
    };
    constexpr DetectedContent kFits{"image/fits", ContentClass::Picture, "imaging.content-signature.fits-picture"};
    constexpr DetectedContent kMiff{"image/x-miff", ContentClass::Picture, "imaging.content-signature.miff-picture"};

    // "P7" on a line of its own and an ENDHDR line before the head ends: the header of a PAM, which a text that merely
    // starts with P7 does not have.
    bool pam(Head head) {
      return (head.starts_with("P7\n") || head.starts_with("P7\r\n")) && head.contains("\nENDHDR");
    }
  } // namespace

  std::optional<DetectedContent> detectOwnPicture(Head head) {
    if (pam(head)) {
      return kPam;
    }
    if (head.starts_with("SIMPLE  =")) {
      return kFits;
    }
    return head.starts_with("id=ImageMagick") ? std::optional(kMiff) : std::nullopt;
  }
} // namespace luciole
