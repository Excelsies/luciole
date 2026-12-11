#include "column_preview_look_support.h"
#include "magick_support.h"
#include "thumbnails/magick_picture.h"

#include <print>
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

  // Bytes the system calls text, under the name of their own format: the name says what the file is.
  // 160 by 120 pixels of four 16-bit samples, the last one all zero: the system looks at the first 4 KiB only and types
  // the file text/plain, although it is no text.
  std::string textPam() {
    std::string out = "P7\nWIDTH 160\nHEIGHT 120\nDEPTH 4\nMAXVAL 65535\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
    for (int pixel = 0; pixel < 160 * 120; ++pixel) {
      out += "\xEE\xEE"
             "3333\xFF\xFF";
    }
    out.replace(out.size() - 8, 8, 8, '\0');
    return out;
  }

  void namedPicturesTypedAsText(Rig& rig) {
    check(rig, {"pam.pam", textPam(), "text/plain", "picture", ""});
    // The kind in the header is the picture's, not the text the system took the file for.
    const auto kind = luciole::fileTypeDescription(
        luciole::FileType::Regular, false, luciole::InternedText("image/x-portable-arbitrarymap")
    );
    TEST_CHECK(rig.view->kindLabel().text() == kind);
    TEST_CHECK(
        rig.view->kindLabel().text()
        != luciole::fileTypeDescription(luciole::FileType::Regular, false, luciole::InternedText("text/plain"))
    );
    TEST_CHECK(rig.view->factsLabel().text().contains("160 × 120"));
    // A text file under the name is text.
    check(rig, {"plain.pam", kWords, "text/plain", "text", ""});
  }

  // A MIFF file whose first 4 KiB are text to the system (a long comment) and whose pixels are not.
  void namedMiffTypedAsText(Rig& rig) {
    if (!luciole::test::magick::toolsWork()) {
      std::println("skipped: the MIFF typed as text, because ImageMagick and a working Bubblewrap are not both here");
      return;
    }
    const auto flat = luciole::test::magick::flatMiff();
    const std::string text(flat.begin(), flat.end());
    const auto at = text.find("depth=8\n") + 8;
    const std::string bytes = text.substr(0, at) + "comment={" + std::string(5000, 'x') + "}\n" + text.substr(at);
    check(rig, {"paint2.miff", bytes, "text/plain", "picture", ""});
    check(rig, {"plain.miff", kWords, "text/plain", "text", ""});
  }

  // A valid FITS file whose first part holds no data and whose one extension is a table: there is no picture to show,
  // and the sentence says so.
  void aFitsFileOfTables(Rig& rig) {
    std::string out;
    const auto card = [&](std::string_view text) { out += std::string(text) + std::string(80 - text.size(), ' '); };
    card("SIMPLE  =                    T");
    card("BITPIX  =                    8");
    card("NAXIS   =                    0");
    card("EXTEND  =                    T");
    out += "END" + std::string(77, ' ');
    out.resize(2880, ' ');
    card("XTENSION= 'BINTABLE'");
    card("BITPIX  =                    8");
    card("NAXIS   =                    2");
    card("NAXIS1  =                    4");
    card("NAXIS2  =                    1");
    out += "END" + std::string(77, ' ');
    out.resize(2880 * 2, ' ');
    out += "\x01\x02\x03\x04"s;
    out.resize(2880 * 3, '\0');
    check(rig, {"tables.fits", out, "application/fits", "failed", ""});
    TEST_CHECK(
        rig.view->message() == "This file holds no picture in its first part, and its other parts are not read."
    );
    TEST_CHECK(badge(rig) == "No picture");
  }

  void miffByItsBytes(Rig& rig) {
    if (!luciole::test::magick::toolsWork()) {
      std::println("skipped: the MIFF by its bytes, because ImageMagick and a working Bubblewrap are not both here");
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
    namedPicturesTypedAsText(rig);
    aFitsFileOfTables(rig);
    miffByItsBytes(rig);
    namedMiffTypedAsText(rig);
  });
}
