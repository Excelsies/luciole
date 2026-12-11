#include "imaging/own_picture_type.h"
#include "test_check.h"

#include <print>
#include <string_view>

// The picture type a file is read as when the system's type does not say it is a picture.
namespace {
  struct Row {
    std::string_view systemType, name;
    std::optional<std::string_view> expected;
  };

  void typesFollowTheSystemTypeAndTheName() {
    constexpr std::string_view kKrita = "image/x-krita", kFits = "image/fits", kPam = "image/x-portable-arbitrarymap",
                               kMiff = "image/x-miff";
    const Row rows[] = {
        // A type that names the format needs no name.
        {"application/x-krita", "paint.kra", kKrita},
        {"application/x-krita", "paint", kKrita},
        {"application/fits", "sky.fits", kFits},
        {"application/fits", "sky", kFits},
        // A type that says little needs the name, in any case of letters.
        {"application/zip", "paint.kra", kKrita},
        {"application/octet-stream", "PAINT.KRA", kKrita},
        {"", "paint.kra", kKrita},
        {"application/octet-stream", "sky.fts", kFits},
        {"", "image.pam", kPam},
        {"application/octet-stream", "image.pam", kPam},
        {"", "paint.MIFF", kMiff},
        {"application/octet-stream", "paint.miff", kMiff},
        // Plain text under the name of a format stays text, and so does a Garmin activity file: .fit is no FITS name.
        {"text/plain", "image.pam", std::nullopt},
        {"text/plain", "paint.miff", std::nullopt},
        {"text/plain", "sky.fits", std::nullopt},
        {"text/plain", "sky.fts", std::nullopt},
        {"application/octet-stream", "activity.fit", std::nullopt},
        {"", "activity.fit", std::nullopt},
        {"application/fits", "activity.fit", std::nullopt},
        // A name does not override a type that says another thing, nor does a type that says little name a format.
        {"image/png", "image.pam", std::nullopt},
        {"text/plain", "notes.txt", std::nullopt},
        {"application/zip", "archive.zip", std::nullopt},
        {"application/octet-stream", "data.bin", std::nullopt},
        {"application/octet-stream", "kra", std::nullopt},
        {"application/pdf", "paper.fits", std::nullopt},
        {"text/plain", "pam", std::nullopt},
        {"image/png", "paint.miff", std::nullopt},
        {"text/plain", "miff", std::nullopt},
        // Types the system already spells as pictures are left to the loaders.
        {"image/fits", "sky.fits", std::nullopt},
        {"image/openraster", "paint.ora", std::nullopt},
    };
    for (const auto& row : rows) {
      const auto found = luciole::ownPictureType(row.systemType, row.name);
      if (found != row.expected) {
        std::println(stderr, "{} ({}): {}", row.name, row.systemType, found.value_or("none"));
      }
      TEST_CHECK(found == row.expected);
    }
  }

  // A name that is no picture's by itself: .fit is FITS only with the signature, which the caller checks.
  void aNameThatNeedsTheSignature() {
    constexpr std::string_view kFits = "image/fits";
    const Row rows[] = {
        {"application/fits", "sky.fit", kFits},
        {"application/fits", "SKY.FIT", kFits},
        {"text/plain", "sky.fit", kFits},
        {"application/octet-stream", "sky.fit", kFits},
        {"", "sky.fit", kFits},
        {"image/fits", "sky.fit", kFits},
        {"image/fits", "sky.fits", std::nullopt},
        {"application/fits", "sky.fits", std::nullopt}, // a name of its own: no signature needed
        {"application/fits", "fit", std::nullopt},
        {"image/png", "sky.fit", std::nullopt},
        {"application/pdf", "sky.fit", std::nullopt},
        {"text/plain", "image.pam", std::nullopt},
    };
    for (const auto& row : rows) {
      const auto found = luciole::namedOnlyWithSignature(row.systemType, row.name);
      if (found != row.expected) {
        std::println(stderr, "{} ({}): {}", row.name, row.systemType, found.value_or("none"));
      }
      TEST_CHECK(found == row.expected);
    }
  }
} // namespace

int main() {
  typesFollowTheSystemTypeAndTheName();
  aNameThatNeedsTheSignature();
  std::println("own-picture-type: all checks passed");
  return 0;
}
