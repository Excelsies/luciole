#include "column_preview_look_support.h"
#include "magick_support.h"
#include "thumbnails/magick_picture.h"

#include <string>

// PAM, FITS and MIFF files, which the application reads or has ImageMagick read: told by their bytes, not by a name
// that plain text or a Garmin activity file can carry. Files are typed by the real listing, as in a window.
namespace {
  using namespace luciole::test::look;
  using namespace std::string_literals;

  // The header of a PAM of 2 by 2 pixels and three samples, then bytes that are not text.
  std::string p7() {
    return "P7\nWIDTH 2\nHEIGHT 2\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n"
           "\xFF\x00\x00\x00\xFF\x00\x00\x00\xFF\xF0\xF0\x10"s;
  }

  // One image block of 4 by 3 samples of a byte, behind a header block.
  std::string fits() {
    std::string out;
    const auto card = [&](std::string_view keyword, std::string_view value) {
      std::string text = std::string(keyword)
          + std::string(8 - keyword.size(), ' ')
          + "= "
          + std::string(20 - value.size(), ' ')
          + std::string(value);
      out += text + std::string(80 - text.size(), ' ');
    };
    card("SIMPLE", "T");
    card("BITPIX", "8");
    card("NAXIS", "2");
    card("NAXIS1", "4");
    card("NAXIS2", "3");
    out += "END" + std::string(77, ' ');
    out.resize(2880, ' ');
    out += "\x01\x80\xFF\x20\x30\x90\xA0\x10\x00\x44\x55\xEE"s;
    out.resize(2880 * 2, '\0');
    return out;
  }

  // The header of a Garmin activity file: 14 bytes, the tag ".FIT", then records.
  std::string garmin() {
    return "\x0E\x10\x43\x08\x40\x00\x00\x00.FIT\x12\x34\x40\x00\x01\x00\x00\x16\x04\x01\x04\x86\xFF\xFE\x80"s;
  }

  const std::string kWords = "just some words\nin a file\n";

  // Plain text and a Garmin file under these names are no pictures: they show as they did before the names were read.
  void namesDoNotMakePictures(Rig& rig) {
    check(rig, {"words.pam", kWords, "text/plain", "text", ""});
    check(rig, {"words.miff", kWords, "text/plain", "text", ""});
    // The system types the name itself: the picture fails and the look takes the text it is.
    check(rig, {"words.fits", kWords, "application/fits", "text", namedNote("application/fits", "text")});
    check(rig, {"activity.fit", garmin(), "application/fits", "card", ""});
  }

  // A real PAM or FITS file is a picture under the name of its format and under any other.
  void bytesMakePictures(Rig& rig) {
    check(rig, {"sky.fits", fits(), "application/fits", "picture", ""});
    check(rig, {"sky.fts", fits(), "application/fits", "picture", ""});
    check(rig, {"sky.fit", fits(), "application/fits", "picture", namedNote("application/fits", "a FITS picture")});
    check(rig, {"scan.pam", p7(), "application/octet-stream", "picture", ""});
    check(
        rig,
        {"scan.bin", p7(), "application/octet-stream", "picture",
         "This file holds a PAM picture, which its name does not say."}
    );
    check(rig, {"sky.bin", fits(), "application/fits", "picture", ""});
  }

  void miffByItsBytes(Rig& rig) {
    if (!luciole::magickAvailable()) {
      return;
    }
    const auto miff = luciole::test::own::Bytes(luciole::test::magick::flatMiff());
    const std::string bytes(miff.begin(), miff.end());
    check(rig, {"paint.miff", bytes, "application/octet-stream", "picture", ""});
    check(
        rig,
        {"paint.bin", bytes, "application/octet-stream", "picture",
         "This file holds a MIFF picture, which its name does not say."}
    );
  }
} // namespace

int main(int argc, char** argv) {
  return luciole::test::look::run(argc, argv, "column-preview-look-picture", [](Rig& rig) {
    namesDoNotMakePictures(rig);
    bytesMakePictures(rig);
    miffByItsBytes(rig);
  });
}
