#include "own_picture_support.h"

#include <bit>
#include <cstring>
#include <print>
#include <vector>

// The Netpbm family and its neighbors the readers of the application's own decode: farbfeld, PAM and PFM; PBM, PGM and
// PPM go through the system loader, which the last checks confirm.
namespace {
  using namespace luciole::test::own;
  using luciole::ImageFailure;

  constexpr std::string_view kFarbfeld = "image/x-farbfeld";
  constexpr std::string_view kPam = "image/x-portable-arbitrarymap";
  constexpr std::string_view kPfm = "image/x-pfm";

  void sample16(Bytes& out, std::uint8_t high, std::uint8_t low) {
    out.push_back(high);
    out.push_back(low);
  }

  Bytes farbfeld() {
    Bytes out;
    put(out, "farbfeld");
    be32(out, 3);
    be32(out, 2);
    const std::array<std::array<std::uint8_t, 4>, 6> pixels{{
        {255, 0, 0, 255},
        {0, 255, 0, 255},
        {0, 0, 255, 128},
        {16, 32, 48, 64},
        {255, 255, 255, 255},
        {128, 128, 128, 0},
    }};
    for (const auto& pixel : pixels) {
      for (const auto value : pixel) {
        sample16(out, value, value); // 0xHHHH
      }
    }
    return out;
  }

  void farbfeldReads() {
    const std::array<Pixel, 6> expected{{
        {255, 0, 0, 255},
        {0, 255, 0, 255},
        {0, 0, 255, 128},
        {16, 32, 48, 64},
        {255, 255, 255, 255},
        {128, 128, 128, 0},
    }};
    expectPixels(farbfeld(), kFarbfeld, 3, 2, expected);
    // The high byte of a 16-bit sample is the 8-bit one.
    Bytes one;
    put(one, "farbfeld");
    be32(one, 1);
    be32(one, 1);
    sample16(one, 0x80, 0xFF);
    sample16(one, 0x12, 0x00);
    sample16(one, 0xFE, 0x7F);
    sample16(one, 0xFF, 0xFF);
    expectPixels(one, kFarbfeld, 1, 1, std::array<Pixel, 1>{{{0x80, 0x12, 0xFE, 0xFF}}});
  }

  void farbfeldRefuses() {
    truncatedIsDamaged(farbfeld(), kFarbfeld);
    Bytes lookalike;
    put(lookalike, "farbfeld");
    be32(lookalike, 0);
    be32(lookalike, 5);
    expectFailure(lookalike, kFarbfeld, ImageFailure::Unreadable);
    Bytes huge;
    put(huge, "farbfeld");
    be32(huge, 0xFFFFFFF0U);
    be32(huge, 0xFFFFFFF0U);
    huge.resize(huge.size() + 16);
    expectFailure(huge, kFarbfeld, ImageFailure::TooLarge);
    Bytes beyondBudget;
    put(beyondBudget, "farbfeld");
    be32(beyondBudget, 2000);
    be32(beyondBudget, 2000);
    expectFailure(beyondBudget, kFarbfeld, ImageFailure::TooLarge);
    expectFailure({'f', 'a', 'r', 'b'}, kFarbfeld, ImageFailure::Unreadable);
    survivesDamage(farbfeld(), kFarbfeld);
  }

  Bytes pam(std::string_view header, const Bytes& body) {
    Bytes out;
    put(out, header);
    out.insert(out.end(), body.begin(), body.end());
    return out;
  }

  void pamReads() {
    // RGB_ALPHA, 16 bits, a comment in the header.
    Bytes sixteen;
    for (const std::uint8_t v :
         {0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0}) {
      sixteen.push_back(v);
    }
    expectPixels(
        pam("P7\n# a comment\nWIDTH 2\nHEIGHT 1\nDEPTH 4\nMAXVAL 65535\nTUPLTYPE RGB_ALPHA\nENDHDR\n", sixteen), kPam,
        2, 1, std::array<Pixel, 2>{{{255, 0, 0, 128}, {0x12, 0x56, 0x9A, 0xDE}}}
    );
    expectPixels(
        pam("P7\nWIDTH 2\nHEIGHT 2\nDEPTH 1\nMAXVAL 255\nTUPLTYPE GRAYSCALE\nENDHDR\n", {0, 85, 170, 255}), kPam, 2, 2,
        std::array<Pixel, 4>{{{0, 0, 0, 255}, {85, 85, 85, 255}, {170, 170, 170, 255}, {255, 255, 255, 255}}}
    );
    expectPixels(
        pam("P7\nHEIGHT 1\nWIDTH 2\nDEPTH 2\nMAXVAL 255\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n", {10, 20, 30, 40}), kPam,
        2, 1, std::array<Pixel, 2>{{{10, 10, 10, 20}, {30, 30, 30, 40}}}
    );
    // A small maximum scales to the full range.
    expectPixels(
        pam("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 3\nMAXVAL 15\nTUPLTYPE RGB\nENDHDR\n", {15, 5, 0}), kPam, 1, 1,
        std::array<Pixel, 1>{{{255, 85, 0, 255}}}
    );
    expectPixels(
        pam("P7\nWIDTH 2\nHEIGHT 1\nDEPTH 1\nMAXVAL 1\nTUPLTYPE BLACKANDWHITE\nENDHDR\n", {0, 1}), kPam, 2, 1,
        std::array<Pixel, 2>{{{0, 0, 0, 255}, {255, 255, 255, 255}}}
    );
    // CRLF line ends.
    expectPixels(
        pam("P7\r\nWIDTH 1\r\nHEIGHT 1\r\nDEPTH 1\r\nMAXVAL 255\r\nTUPLTYPE GRAYSCALE\r\nENDHDR\r\n", {9}), kPam, 1, 1,
        std::array<Pixel, 1>{{{9, 9, 9, 255}}}
    );
  }

  void pamRefuses() {
    const auto whole =
        pam("P7\nWIDTH 2\nHEIGHT 2\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n",
            {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    truncatedIsDamaged(whole, kPam);
    survivesDamage(whole, kPam);
    // Inks of a printing process are not colors of a screen.
    expectFailure(
        pam("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 4\nMAXVAL 255\nTUPLTYPE CMYK\nENDHDR\n", {1, 2, 3, 4}), kPam,
        ImageFailure::Unreadable
    );
    expectFailure(pam("P7\nWIDTH 1\nDEPTH 1\nMAXVAL 255\nENDHDR\n", {1}), kPam, ImageFailure::Unreadable);
    expectFailure(
        pam("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 5\nMAXVAL 255\nENDHDR\n", {1, 2, 3, 4, 5}), kPam, ImageFailure::Unreadable
    );
    expectFailure(pam("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 0\nENDHDR\n", {1}), kPam, ImageFailure::Unreadable);
    expectFailure(
        pam("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 65536\nENDHDR\n", {1, 1}), kPam, ImageFailure::Unreadable
    );
    expectFailure(pam("P7\nWIDTH 1x\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nENDHDR\n", {1}), kPam, ImageFailure::Unreadable);
    // No end of header within the bytes read for it.
    expectFailure(pam("P7\n" + std::string(8000, '#'), {}), kPam, ImageFailure::Unreadable);
    expectFailure(
        pam("P7\nWIDTH 4294967295\nHEIGHT 4294967295\nDEPTH 4\nMAXVAL 65535\nENDHDR\n", {1, 2}), kPam,
        ImageFailure::TooLarge
    );
    expectFailure(pam("P7\nWIDTH 1500\nHEIGHT 1500\nDEPTH 1\nMAXVAL 255\nENDHDR\n", {1}), kPam, ImageFailure::TooLarge);
  }

  Bytes pfm(std::string_view header, const std::vector<float>& values, bool bigEndian) {
    Bytes out;
    put(out, header);
    for (const float value : values) {
      auto bits = std::bit_cast<std::uint32_t>(value);
      if (bigEndian) {
        be32(out, bits);
      } else {
        le32(out, bits);
      }
    }
    return out;
  }

  void pfmReads() {
    // 3 x 2 color; the first row stored is the bottom one. Values clamp to 0..1 and round to 8 bits.
    const std::vector<float> rgb{
        0.0F, 0.0F, 1.0F, /**/ 1.0F, 1.0F, 1.0F, /**/ 0.5F,  2.0F,  -1.0F, // bottom row
        1.0F, 0.0F, 0.0F, /**/ 0.0F, 1.0F, 0.0F, /**/ 0.25F, 0.75F, 0.1F   // top row
    };
    const std::array<Pixel, 6> expected{{
        {255, 0, 0, 255},
        {0, 255, 0, 255},
        {64, 191, 26, 255},
        {0, 0, 255, 255},
        {255, 255, 255, 255},
        {128, 255, 0, 255},
    }};
    expectPixels(pfm("PF\n3 2\n-1.0\n", rgb, false), kPfm, 3, 2, expected);
    expectPixels(pfm("PF\n3 2\n1.0\n", rgb, true), kPfm, 3, 2, expected);
    expectPixels(
        pfm("Pf\n2 1\n-1.0\n", {0.0F, 0.5F}, false), kPfm, 2, 1,
        std::array<Pixel, 2>{{{0, 0, 0, 255}, {128, 128, 128, 255}}}
    );
  }

  void pfmRefuses() {
    const auto whole = pfm("PF\n2 2\n-1.0\n", std::vector<float>(12, 0.5F), false);
    truncatedIsDamaged(whole, kPfm);
    survivesDamage(whole, kPfm);
    expectFailure(pfm("PF\n2 2\n0.0\n", std::vector<float>(12, 0.5F), false), kPfm, ImageFailure::Unreadable);
    expectFailure(pfm("PX\n2 2\n-1.0\n", std::vector<float>(12, 0.5F), false), kPfm, ImageFailure::Unreadable);
    expectFailure(pfm("PF\n0 2\n-1.0\n", std::vector<float>(12, 0.5F), false), kPfm, ImageFailure::Unreadable);
    expectFailure(pfm("PF\n4294967295 4294967295\n-1.0\n", {1.0F}, false), kPfm, ImageFailure::TooLarge);
    expectFailure(pfm("PF\n2000 2000\n-1.0\n", {1.0F}, false), kPfm, ImageFailure::TooLarge);
    expectFailure(pfm("PF\n2 2 \n-1.0\n", std::vector<float>(12, 0.5F), false), kPfm, ImageFailure::Unreadable);
  }

  // PBM, PGM and PPM, plain and raw, come through the system loader.
  void portableMapsStillRead() {
    constexpr std::string_view kPnm = "image/x-portable-pixmap";
    const std::array<Pixel, 2> black_white{{{0, 0, 0, 255}, {255, 255, 255, 255}}};
    expectPixels(pam("P1\n2 1\n1 0\n", {}), kPnm, 2, 1, black_white);
    expectPixels(pam("P4\n2 1\n", {0x80}), kPnm, 2, 1, black_white);
    const std::array<Pixel, 2> grays{{{0, 0, 0, 255}, {255, 255, 255, 255}}};
    expectPixels(pam("P2\n2 1\n255\n0 255\n", {}), kPnm, 2, 1, grays);
    expectPixels(pam("P5\n2 1\n255\n", {0, 255}), kPnm, 2, 1, grays);
    const std::array<Pixel, 2> colors{{{255, 0, 0, 255}, {0, 0, 255, 255}}};
    expectPixels(pam("P3\n2 1\n255\n255 0 0 0 0 255\n", {}), kPnm, 2, 1, colors);
    expectPixels(pam("P6\n2 1\n255\n", {255, 0, 0, 0, 0, 255}), kPnm, 2, 1, colors);
  }
} // namespace

int main() {
  portableMapsStillRead();
  farbfeldReads();
  farbfeldRefuses();
  pamReads();
  pamRefuses();
  pfmReads();
  pfmRefuses();
  std::println("own-picture-netpbm: all checks passed");
  return 0;
}
