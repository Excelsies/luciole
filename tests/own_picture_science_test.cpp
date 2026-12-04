#include "own_picture_support.h"

#include <bit>
#include <cstring>
#include <print>
#include <string>
#include <vector>

// FITS and DPX: the formats of astronomy and of film scans.
namespace {
  using namespace luciole::test::own;
  using luciole::ImageFailure;

  // --- FITS ---------------------------------------------------------------------------------------------------------

  constexpr std::string_view kFits = "image/fits";

  std::string card(std::string_view keyword, std::string_view value) {
    std::string out(keyword);
    out.resize(8, ' ');
    out += "= ";
    out.append(20 - std::min<std::size_t>(20, value.size()), ' ');
    out += value;
    out.resize(80, ' ');
    return out;
  }

  Bytes fitsHeader(
      std::string_view bitpix, std::string_view axes, std::string_view width, std::string_view height,
      const std::vector<std::string>& more = {}
  ) {
    std::string text = card("SIMPLE", "T") + card("BITPIX", bitpix) + card("NAXIS", axes);
    if (axes != "0") {
      text += card("NAXIS1", width) + card("NAXIS2", height);
    }
    for (const auto& line : more) {
      text += line;
    }
    text += std::string("END").append(77, ' ');
    text.resize((text.size() + 2879) / 2880 * 2880, ' ');
    return {text.begin(), text.end()};
  }

  // The pictures below hold 0, 51, ... 255 in the file's order, from the bottom row up.
  Bytes fits(std::string_view bitpix, const Bytes& samples, const std::vector<std::string>& more = {}) {
    auto out = fitsHeader(bitpix, "2", "3", "2", more);
    out.insert(out.end(), samples.begin(), samples.end());
    out.resize((out.size() + 2879) / 2880 * 2880, 0);
    return out;
  }

  const std::array<Pixel, 6> kStretched{{
      {153, 153, 153, 255},
      {204, 204, 204, 255},
      {255, 255, 255, 255},
      {0, 0, 0, 255},
      {51, 51, 51, 255},
      {102, 102, 102, 255},
  }};

  void fitsReads() {
    expectPixels(fits("8", {0, 51, 102, 153, 204, 255}), kFits, 3, 2, kStretched);
    Bytes sixteen;
    for (const std::uint32_t v : {0, 1020, 2040, 3060, 4080, 5100}) {
      be16(sixteen, v);
    }
    expectPixels(fits("16", sixteen), kFits, 3, 2, kStretched);
    // Unsigned 16 bits are stored as signed with an offset; the picture is the same.
    Bytes signedOffset;
    for (const std::int32_t v : {0, 1020, 2040, 3060, 4080, 5100}) {
      be16(signedOffset, static_cast<std::uint16_t>(v - 32768));
    }
    expectPixels(fits("16", signedOffset, {card("BZERO", "32768"), card("BSCALE", "1.0")}), kFits, 3, 2, kStretched);
    Bytes wide;
    for (const std::uint32_t v : {0, 51000, 102000, 153000, 204000, 255000}) {
      be32(wide, v);
    }
    expectPixels(fits("32", wide), kFits, 3, 2, kStretched);
    Bytes single, twice;
    for (const float v : {0.0F, 0.2F, 0.4F, 0.6F, 0.8F, 1.0F}) {
      be32(single, std::bit_cast<std::uint32_t>(v));
    }
    expectPixels(fits("-32", single), kFits, 3, 2, kStretched);
    for (const double v : {0.0, 0.2, 0.4, 0.6, 0.8, 1.0}) {
      const auto bits = std::bit_cast<std::uint64_t>(v);
      be32(twice, static_cast<std::uint32_t>(bits >> 32));
      be32(twice, static_cast<std::uint32_t>(bits));
    }
    expectPixels(fits("-64", twice), kFits, 3, 2, kStretched);
    // A negative scale turns the picture over.
    const std::array<Pixel, 6> inverted{{
        {102, 102, 102, 255},
        {51, 51, 51, 255},
        {0, 0, 0, 255},
        {255, 255, 255, 255},
        {204, 204, 204, 255},
        {153, 153, 153, 255},
    }};
    expectPixels(fits("16", sixteen, {card("BSCALE", "-1.0E0")}), kFits, 3, 2, inverted);
    auto plane = fitsHeader("8", "3", "3", "2", {card("NAXIS3", "1")});
    plane.insert(plane.end(), {0, 51, 102, 153, 204, 255});
    plane.resize(plane.size() + 2880 - 6, 0);
    expectPixels(plane, kFits, 3, 2, kStretched);
    // A flat picture has no range to stretch.
    expectPixels(
        fits("8", {7, 7, 7, 7, 7, 7}), kFits, 3, 2,
        std::array<Pixel, 6>{
            {{0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}}
        }
    );
    // Not-a-number and infinite values are black and take no part in the range.
    Bytes holes;
    for (const std::uint32_t bits : {0x7FC00000U, 0x00000000U, 0x3F800000U, 0x3F000000U, 0x7F800000U, 0x3F800000U}) {
      be32(holes, bits);
    }
    expectPixels(
        fits("-32", holes), kFits, 3, 2,
        std::array<Pixel, 6>{
            {{128, 128, 128, 255},
             {0, 0, 0, 255},
             {255, 255, 255, 255},
             {0, 0, 0, 255},
             {0, 0, 0, 255},
             {255, 255, 255, 255}}
        }
    );
  }

  void fitsRefuses() {
    const auto whole = fits("8", {0, 51, 102, 153, 204, 255});
    // The data unit ends on a block, which a file may be cut short of after the last sample.
    const Bytes cut(whole.begin(), whole.end() - 2880 + 6);
    truncatedIsDamaged(cut, kFits, 1);
    survivesDamage(whole, kFits);
    expectFailure(fitsHeader("8", "0", "", ""), kFits, ImageFailure::Unreadable); // a file of tables
    auto three = fitsHeader("8", "3", "3", "2", {card("NAXIS3", "3")});
    three.resize(three.size() + 2880, 0);
    expectFailure(three, kFits, ImageFailure::Unreadable);
    auto flag = whole;
    flag[29] = 'F'; // SIMPLE = F
    expectFailure(flag, kFits, ImageFailure::Unreadable);
    expectFailure(fits("12", {1, 2, 3, 4, 5, 6}), kFits, ImageFailure::Unreadable);
    expectFailure(fitsHeader("8", "2", "0", "2"), kFits, ImageFailure::Unreadable);
    expectFailure(fitsHeader("8", "2", "x", "2"), kFits, ImageFailure::Unreadable);
    expectFailure(fitsHeader("8", "2", "99999999999", "2"), kFits, ImageFailure::Unreadable);
    expectFailure(fitsHeader("8", "2", "4294967295", "4294967295"), kFits, ImageFailure::TooLarge);
    expectFailure(fitsHeader("-64", "2", "1500", "1500"), kFits, ImageFailure::TooLarge);
    // No END within the blocks a header may take.
    Bytes endless(2880 * 70, ' ');
    const auto first = fitsHeader("8", "2", "3", "2");
    std::memcpy(endless.data(), first.data(), 5 * 80);
    expectFailure(endless, kFits, ImageFailure::Unreadable);
    expectFailure(Bytes(100, ' '), kFits, ImageFailure::Unreadable);
    auto scale = fits("16", Bytes(12, 1), {card("BSCALE", "0.0")});
    expectFailure(scale, kFits, ImageFailure::Unreadable);
  }

  // --- DPX ----------------------------------------------------------------------------------------------------------

  constexpr std::string_view kDpx = "image/dpx";

  constexpr std::array<std::array<std::uint8_t, 3>, 6> kGradient{{
      {255, 0, 0},
      {0, 255, 0},
      {0, 0, 255},
      {10, 20, 30},
      {100, 110, 120},
      {250, 251, 252},
  }};
  const std::array<Pixel, 6> kOpaque{{
      {255, 0, 0, 255},
      {0, 255, 0, 255},
      {0, 0, 255, 255},
      {10, 20, 30, 255},
      {100, 110, 120, 255},
      {250, 251, 252, 255},
  }};

  struct Film {
    bool little = false;
    std::uint8_t descriptor = 50, depth = 8;
    std::uint16_t packing = 0, encoding = 0, elements = 1;
    std::uint32_t width = 3, height = 2, endOfLine = 0;
    std::uint32_t offset = 2048;
    Bytes data;
  };

  Bytes dpx(const Film& film) {
    Bytes out(2048, 0);
    const auto set32 = [&](std::size_t at, std::uint32_t value) {
      for (std::size_t i = 0; i < 4; ++i) {
        out[at + i] = static_cast<std::uint8_t>(value >> (film.little ? 8 * i : 24 - 8 * i));
      }
    };
    const auto set16 = [&](std::size_t at, std::uint32_t value) {
      out[at + (film.little ? 0 : 1)] = static_cast<std::uint8_t>(value);
      out[at + (film.little ? 1 : 0)] = static_cast<std::uint8_t>(value >> 8);
    };
    const std::string_view magic = film.little ? "XPDS" : "SDPX";
    std::memcpy(out.data(), magic.data(), 4);
    set32(4, film.offset);
    std::memcpy(out.data() + 8, "V2.0", 4);
    set32(16, static_cast<std::uint32_t>(film.offset + film.data.size()));
    set16(770, film.elements);
    set32(772, film.width);
    set32(776, film.height);
    out[800] = film.descriptor;
    out[803] = film.depth;
    set16(804, film.packing);
    set16(806, film.encoding);
    set32(808, film.offset);
    set32(812, film.endOfLine);
    out.resize(film.offset, 0);
    out.insert(out.end(), film.data.begin(), film.data.end());
    return out;
  }

  // The gradient, with `alpha` as a fourth sample when it is set; samples of `depth` bits in the file's byte order.
  Film gradient(std::uint8_t depth, bool alpha, bool little) {
    Film film;
    film.depth = depth;
    film.little = little;
    film.descriptor = alpha ? 51 : 50;
    for (std::size_t y = 0; y < 2; ++y) {
      for (std::size_t x = 0; x < 3; ++x) {
        for (std::size_t c = 0; c < (alpha ? 4U : 3U); ++c) {
          const std::uint8_t v = c < 3 ? kGradient[y * 3 + x][c] : static_cast<std::uint8_t>(200 + x);
          if (depth == 8) {
            film.data.push_back(v);
          } else if (little) {
            film.data.push_back(0x55);
            film.data.push_back(v);
          } else {
            film.data.push_back(v);
            film.data.push_back(0x55);
          }
        }
      }
      // Every row starts on a 32-bit boundary.
      while (film.data.size() % 4 != 0) {
        film.data.push_back(0xEE);
      }
    }
    return film;
  }

  // Ten bits a sample, three to a 32-bit word with the spare bits at the bottom (method A) or the top (B). The samples
  // are the 8-bit ones times four plus one.
  Film tenBits(std::uint16_t packing, bool little) {
    Film film;
    film.depth = 10;
    film.packing = packing;
    film.little = little;
    for (std::size_t y = 0; y < 2; ++y) {
      for (std::size_t x = 0; x < 3; ++x) {
        std::uint32_t word = 0;
        for (std::size_t c = 0; c < 3; ++c) {
          const std::uint32_t v = kGradient[y * 3 + x][c] * 4U + 1U;
          word |= v << ((packing == 1 ? 22 : 20) - 10 * c);
        }
        for (std::size_t i = 0; i < 4; ++i) {
          film.data.push_back(static_cast<std::uint8_t>(word >> (little ? 8 * i : 24 - 8 * i)));
        }
      }
    }
    return film;
  }

  void dpxReads() {
    expectPixels(dpx(gradient(8, false, false)), kDpx, 3, 2, kOpaque);
    expectPixels(dpx(gradient(8, false, true)), kDpx, 3, 2, kOpaque);
    auto alpha = kOpaque;
    for (std::size_t i = 0; i < 6; ++i) {
      alpha[i][3] = static_cast<std::uint8_t>(200 + i % 3);
    }
    expectPixels(dpx(gradient(16, true, false)), kDpx, 3, 2, alpha);
    expectPixels(dpx(gradient(16, true, true)), kDpx, 3, 2, alpha);
    expectPixels(dpx(tenBits(1, false)), kDpx, 3, 2, kOpaque);
    expectPixels(dpx(tenBits(2, false)), kDpx, 3, 2, kOpaque);
    expectPixels(dpx(tenBits(1, true)), kDpx, 3, 2, kOpaque);
    // Rows may be padded further, and the data may start further on.
    auto padded = gradient(8, false, false);
    Bytes rows;
    for (std::size_t y = 0; y < 2; ++y) {
      rows.insert(
          rows.end(), padded.data.begin() + static_cast<std::ptrdiff_t>(y * 12),
          padded.data.begin() + static_cast<std::ptrdiff_t>(y * 12 + 12)
      );
      rows.insert(rows.end(), {0xEE, 0xEE, 0xEE});
    }
    padded.data = rows;
    padded.endOfLine = 3;
    padded.offset = 4096;
    expectPixels(dpx(padded), kDpx, 3, 2, kOpaque);
    // Gray: the luma element.
    Film gray;
    gray.descriptor = 6;
    gray.data = {0, 128, 255, 0xEE, 1, 2, 3, 0xEE}; // rows start on 32-bit boundaries
    expectPixels(
        dpx(gray), kDpx, 3, 2,
        std::array<Pixel, 6>{
            {{0, 0, 0, 255}, {128, 128, 128, 255}, {255, 255, 255, 255}, {1, 1, 1, 255}, {2, 2, 2, 255}, {3, 3, 3, 255}}
        }
    );
  }

  void dpxRefuses() {
    for (const auto& film :
         {gradient(8, false, false), gradient(16, true, true), tenBits(1, false), tenBits(2, true)}) {
      truncatedIsDamaged(dpx(film), kDpx, 1);
      survivesDamage(dpx(film), kDpx);
    }
    const auto refused = [](auto change, ImageFailure kind = ImageFailure::Unreadable) {
      auto film = gradient(8, false, false);
      change(film);
      expectFailure(dpx(film), kDpx, kind);
    };
    refused([](Film& f) { f.encoding = 1; });
    refused([](Film& f) { f.elements = 2; });
    refused([](Film& f) { f.descriptor = 100; });
    refused([](Film& f) { f.depth = 12; });
    refused([](Film& f) {
      f.depth = 10;
      f.packing = 0;
    });
    refused([](Film& f) { f.width = 0; });
    refused(
        [](Film& f) {
          f.width = 0xFFFFFFF0U;
          f.height = 0xFFFFFFF0U;
        },
        ImageFailure::TooLarge
    );
    refused([](Film& f) { f.width = f.height = 1500; }, ImageFailure::TooLarge);
    refused([](Film& f) { f.offset = 100; });
    auto beyond = dpx(gradient(8, false, false));
    beyond[809] = beyond[810] = beyond[811] = 0xFF; // the data start, past the end of the file
    expectFailure(beyond, kDpx, ImageFailure::Unreadable);
    auto magic = dpx(gradient(8, false, false));
    magic[0] = 'X';
    expectFailure(magic, kDpx, ImageFailure::Unreadable);
  }
} // namespace

int main() {
  fitsReads();
  fitsRefuses();
  dpxReads();
  dpxRefuses();
  std::println("own-picture-science: all checks passed");
  return 0;
}
