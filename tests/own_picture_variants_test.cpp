#include "own_picture_support.h"

#include <array>
#include <cstring>
#include <limits>
#include <print>

// Spellings of the headers the readers take, and sample values at the edges: PAM header words split by any run of
// spaces or tabs, FITS numbers with a plus sign and a range that does not fit a double, XBM arrays declared const, and
// the rounding of farbfeld.
namespace {
  using namespace luciole::test::own;
  using luciole::ImageFailure;

  void pamWordsAreSplitByRunsOfSpacesAndTabs() {
    Bytes out;
    put(out, "P7\nWIDTH  2\nHEIGHT\t1\nDEPTH \t 3\nMAXVAL   255\nTUPLTYPE RGB\nENDHDR\n");
    out.insert(out.end(), {10, 20, 30, 40, 50, 60});
    expectPixels(
        out, "image/x-portable-arbitrarymap", 2, 1, std::array<Pixel, 2>{{{10, 20, 30, 255}, {40, 50, 60, 255}}}
    );
  }

  std::string card(std::string_view keyword, std::string_view value) {
    std::string out(keyword);
    out.resize(8, ' ');
    out += "= ";
    out.append(20 - value.size(), ' ');
    out += value;
    out.resize(80, ' ');
    return out;
  }

  Bytes fits(std::string_view bitpix, std::string_view width, std::string_view scale, const Bytes& data) {
    std::string text = card("SIMPLE", "T")
        + card("BITPIX", bitpix)
        + card("NAXIS", "2")
        + card("NAXIS1", width)
        + card("NAXIS2", "1")
        + card("BSCALE", scale)
        + std::string("END").append(77, ' ');
    text.resize(2880, ' ');
    Bytes out(text.begin(), text.end());
    out.insert(out.end(), data.begin(), data.end());
    out.resize(2880 * 2, 0);
    return out;
  }

  void fitsNumbersMayStartWithAPlus() {
    expectPixels(
        fits("+8", "+2", "+1.0", {0, 200}), "image/fits", 2, 1,
        std::array<Pixel, 2>{{{0, 0, 0, 255}, {255, 255, 255, 255}}}
    );
  }

  Bytes doubles(std::array<double, 3> values) {
    Bytes out;
    for (const auto value : values) {
      std::uint64_t bits = 0;
      std::memcpy(&bits, &value, sizeof bits);
      be32(out, static_cast<std::uint32_t>(bits >> 32));
      be32(out, static_cast<std::uint32_t>(bits));
    }
    return out;
  }

  // Samples of -1e308, 0 and 1e308 span a range no double holds: the extremes are black and white and the middle is
  // the middle.
  void fitsRangeBeyondADoubleStillStretches() {
    auto bytes = fits("-64", "3", "1.0", doubles({-1e308, 0.0, 1e308}));
    expectPixels(
        bytes, "image/fits", 3, 1, std::array<Pixel, 3>{{{0, 0, 0, 255}, {128, 128, 128, 255}, {255, 255, 255, 255}}}
    );
  }

  Bytes xbm(std::string_view declaration) {
    Bytes out;
    put(out, "#define t_width 8\n#define t_height 2\n");
    put(out, declaration);
    put(out, " t_bits[] = {\n 0x01, 0x80 };\n");
    return out;
  }

  void xbmArraysMayBeConst() {
    const std::array<Pixel, 16> expected = [] {
      std::array<Pixel, 16> pixels;
      for (std::size_t i = 0; i < pixels.size(); ++i) {
        const bool set = i == 0 || i == 15; // bit 0 of the first byte, bit 7 of the second
        pixels[i] = set ? Pixel{0, 0, 0, 255} : Pixel{255, 255, 255, 255};
      }
      return pixels;
    }();
    for (const auto* form :
         {"static unsigned char", "static char", "static const unsigned char", "static const char",
          "static unsigned char const"}) {
      expectPixels(xbm(form), "image/x-xbitmap", 8, 2, expected);
    }
    expectFailure(xbm("static const short"), "image/x-xbitmap", ImageFailure::Unreadable);
    expectFailure(xbm("static const"), "image/x-xbitmap", ImageFailure::Unreadable);
  }

  // 16-bit samples round to 8 bits like the other readers' (value / 257), not truncate: 0x00FF is 1, 0x01FF is 2.
  void farbfeldRounds() {
    Bytes out;
    put(out, "farbfeld");
    be32(out, 1);
    be32(out, 1);
    for (const std::uint32_t sample : {0x00FFU, 0x01FFU, 0xFFFFU, 0x8000U}) {
      be16(out, sample);
    }
    expectPixels(out, "image/x-farbfeld", 1, 1, std::array<Pixel, 1>{{{1, 2, 255, 128}}});
  }
} // namespace

int main() {
  pamWordsAreSplitByRunsOfSpacesAndTabs();
  fitsNumbersMayStartWithAPlus();
  fitsRangeBeyondADoubleStillStretches();
  xbmArraysMayBeConst();
  farbfeldRounds();
  std::println("own-picture-variants: all checks passed");
  return 0;
}
