#include "fs/posix_fd.h"
#include "imaging/image_failure.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/named_picture_head.h"

#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <unistd.h>

// The check of a file's first bytes before the readers of its named picture type: answered from real descriptors.
namespace {
  namespace fs = std::filesystem;
  using luciole::ImageFailure;
  using luciole::namedPictureHeadFits;

  constexpr std::string_view kPamType = "image/x-portable-arbitrarymap";
  constexpr std::string_view kPam = "P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nTUPLTYPE GRAYSCALE\nENDHDR\n\x10";

  void put(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
    TEST_CHECK(out.good());
  }

  luciole::Fd open(const fs::path& path, int flags = O_RDONLY) {
    luciole::Fd fd(::open(path.c_str(), flags | O_CLOEXEC));
    TEST_CHECK(fd.valid());
    return fd;
  }

  void theSignatureDecidesForTextUnderAPictureName(const fs::path& folder) {
    put(folder / "short.pam", kPam); // far shorter than the head that is read
    TEST_CHECK(namedPictureHeadFits(open(folder / "short.pam").get(), "text/plain", "short.pam", kPamType) == true);
    put(folder / "words.pam", "just some words\n");
    const auto words = namedPictureHeadFits(open(folder / "words.pam").get(), "text/plain", "words.pam", kPamType);
    TEST_CHECK(words.has_value() && !*words); // no signature: an answer, not a failure
    // The end of the header lies past the first bytes that are read: not a PAM.
    put(folder / "late.pam", std::string("P7\nWIDTH 1\n") + std::string(5000, '#') + "\nENDHDR\n");
    const auto late = namedPictureHeadFits(open(folder / "late.pam").get(), "text/plain", "late.pam", kPamType);
    TEST_CHECK(late.has_value() && !*late);
  }

  void aFileTheSystemTypesAsAPictureIsNotRead() {
    // The descriptor is not touched: a bad one is no failure.
    TEST_CHECK(namedPictureHeadFits(-1, "image/png", "a.png", "image/png") == true);
  }

  void aFitNameNeedsTheSignature(const fs::path& folder) {
    put(folder / "activity.fit", std::string("\x0E\x10\x43\x08\x40\x00\x00\x00.FIT\x12\x34", 14));
    const auto activity =
        namedPictureHeadFits(open(folder / "activity.fit").get(), "application/fits", "a.fit", "image/fits");
    TEST_CHECK(activity.has_value() && !*activity);
    put(folder / "sky.fit", "SIMPLE  =                    T");
    TEST_CHECK(
        namedPictureHeadFits(open(folder / "sky.fit").get(), "application/fits", "sky.fit", "image/fits") == true
    );
    TEST_CHECK(namedPictureHeadFits(open(folder / "sky.fit").get(), "image/fits", "sky.fit", "image/fits") == true);
    const auto typed = namedPictureHeadFits(open(folder / "activity.fit").get(), "image/fits", "a.fit", "image/fits");
    TEST_CHECK(typed.has_value() && !*typed);
  }

  // A read the system refuses is an unreadable file, not a file with no signature.
  void aFailedReadIsReported(const fs::path& folder) {
    const auto fail = [](const std::expected<bool, std::string>& answer) {
      if (answer) {
        std::println(stderr, "a failed read was answered {}", *answer);
      }
      TEST_CHECK(!answer);
      TEST_CHECK(luciole::imageFailureOf(answer.error()) == ImageFailure::Unreadable);
    };
    fail(namedPictureHeadFits(open(folder).get(), "text/plain", "folder.pam", kPamType)); // EISDIR
    put(folder / "write-only.pam", kPam);
    fail(
        namedPictureHeadFits(open(folder / "write-only.pam", O_WRONLY).get(), "text/plain", "w.pam", kPamType)
    ); // EBADF
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("named-picture-head");
  theSignatureDecidesForTextUnderAPictureName(folder.path());
  aFileTheSystemTypesAsAPictureIsNotRead();
  aFitNameNeedsTheSignature(folder.path());
  aFailedReadIsReported(folder.path());
  std::println("named-picture-head: all checks passed");
  return 0;
}
