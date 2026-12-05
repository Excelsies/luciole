#include "imaging/picture_reading.h"
#include "own_picture_binary_files.h"
#include "own_picture_text_files.h"

#include <array>
#include <stdexcept>

// Every reader of a binary format against the header-field boundary table, and the two headers that once took the
// readers down: a PCX line far longer than its width, and an XWD color mask of 32 bits.
namespace {
  using namespace luciole::test::own;
  using namespace luciole::test::own::table;

  // Version 5, 8 bits, 4 planes, a width of 1, 16,000 rows and 65,535 bytes a line: 4.19 GB of lines, which a file of
  // 66.6 MB of runs of 63 can claim (the guard is 63 bytes of lines for each byte of the file).
  void pcxLongLines(Report& report) {
    const Bytes data(66'575'300, 0x20);
    run(report, "pcx lines of 65535 bytes for a width of 1", pcx(8, 4, 1, 16000, 0xFFFF, data), "image/vnd.zbrush.pcx");
  }

  // A run-length coded SGI of 8000 by 8000 pixels and 4 channels, whose table of 32,000 rows is in the file and whose
  // rows are all empty: nothing of the size may be set aside before a row has been read.
  void sgiTableWithoutRows(Report& report) {
    Bytes bytes(512);
    number(bytes, 0, 474, 2, true);
    bytes[2] = 1;
    bytes[3] = 1;
    number(bytes, 4, 3, 2, true);
    number(bytes, 6, 8000, 2, true);
    number(bytes, 8, 8000, 2, true);
    number(bytes, 10, 4, 2, true);
    bytes.resize(512 + 32000 * 8);
    run(report, "sgi rle of 8000 x 8000 x 4 with empty rows", bytes, "image/x-sgi");
  }

  // 32 bits a pixel, true color, and a red mask of 0xFFFFFFFF: a shift by 32 and a maximum of 0.
  void xwdWideMask(Report& report) {
    Bytes pixels;
    fill(pixels, 16);
    auto file = xwd("xwd", {.pixels = pixels});
    patch(file.valid, {"redMask", 56, 4}, 0xFFFFFFFFU, true);
    run(report, "xwd 32 bits with a red mask of 0xFFFFFFFF", file.valid, file.type);
    patch(file.valid, {"redMask", 56, 4}, 0x0U, true);
    run(report, "xwd 32 bits with a red mask of 0", file.valid, file.type);
  }
} // namespace

int main() {
  bool refused = false;
  try {
    (void)luciole::scaleSample(1, 0);
  } catch (const std::invalid_argument&) {
    refused = true;
  }
  TEST_CHECK(refused);
  Report report;
  pcxLongLines(report);
  sgiTableWithoutRows(report);
  xwdWideMask(report);
  runBinary(report, farbfeld());
  for (const auto& files : {pcxFiles(), sgiFiles(), sunFiles(), wbmpFiles(), xwdFiles(), dpxFiles()}) {
    for (const auto& file : files) {
      runBinary(report, file);
    }
  }
  return finish(report, "own-picture-boundary-binary");
}
