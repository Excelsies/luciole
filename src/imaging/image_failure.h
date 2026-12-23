#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace luciole {
  // Why a picture could not be decoded, as far as a preview says it.
  enum class ImageFailure : std::uint8_t {
    Unreadable,  // a loader refused the bytes, or something else went wrong
    Unsupported, // no loader reads the picture's format
    TooLarge,    // more pixels or bytes than a preview decodes
    TimedOut,    // the helper was stopped for taking too long: no verdict on the file
    Refused,     // the reader's safety rules do not allow the picture's format
    NoPicture,   // a valid file that holds no picture its first part shows (a FITS file of tables)
  };

  // The decoders' failure message for `kind`: a fixed lead-in naming the kind, then `detail`.
  std::string imageFailureMessage(ImageFailure kind, std::string_view detail);

  // The kind a decoder's failure message names; Unreadable for any other message.
  ImageFailure imageFailureOf(std::string_view message);
} // namespace luciole
