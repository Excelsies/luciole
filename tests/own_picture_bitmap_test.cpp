#include "own_picture_support.h"

#include <print>
#include <vector>

// WBMP, XBM and XWD: the small bitmap and window dump formats the application reads itself.
namespace {
  using namespace luciole::test::own;
  using luciole::ImageFailure;

  constexpr Pixel kBlack{0, 0, 0, 255};
  constexpr Pixel kWhite{255, 255, 255, 255};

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

  // Ten pixels in two bytes a row, the bits from the left; true is the set bit.
  std::vector<Pixel> tenWide(const std::array<std::array<std::uint8_t, 2>, 2>& rows, bool setIsBlack) {
    std::vector<Pixel> out;
    for (const auto& row : rows) {
      for (std::size_t x = 0; x < 10; ++x) {
        const bool set = (row[x / 8] >> (7 - x % 8) & 1) != 0;
        out.push_back(set == setIsBlack ? kBlack : kWhite);
      }
    }
    return out;
  }

  // --- WBMP ---------------------------------------------------------------------------------------------------------

  constexpr std::string_view kWbmp = "image/vnd.wap.wbmp";

  Bytes wbmp(const Bytes& sizes, const Bytes& rows) {
    Bytes out{0, 0};
    out.insert(out.end(), sizes.begin(), sizes.end());
    out.insert(out.end(), rows.begin(), rows.end());
    return out;
  }

  void wbmpReads() {
    // A set bit is white.
    expectPixels(wbmp({10, 2}, {0xA5, 0x40, 0xFF, 0xC0}), kWbmp, 10, 2, tenWide({{{0xA5, 0x40}, {0xFF, 0xC0}}}, false));
    // A width over 127 takes two bytes: 160 is 0x81 0x20.
    Bytes wide{0, 0, 0x81, 0x20, 1};
    wide.insert(wide.end(), 20, 0x0F);
    const auto image = luciole::decodeRasterImage(wide, 256, kBudget, nullptr, kWbmp, true);
    TEST_CHECK(image && image->width == 160 && image->height == 1);
    TEST_CHECK(image && image->rgba[0] == 0 && image->rgba[4 * 4] == 255 && image->rgba[4 * 8] == 0);
  }

  void wbmpRefuses() {
    const auto whole = wbmp({10, 2}, {0xA5, 0x40, 0xFF, 0xC0});
    truncatedIsDamaged(whole, kWbmp, 1);
    survivesDamage(whole, kWbmp);
    expectFailure({1, 0, 10, 2, 0, 0, 0, 0}, kWbmp, ImageFailure::Unreadable);
    expectFailure({0, 0x80, 10, 2, 0, 0, 0, 0}, kWbmp, ImageFailure::Unreadable);
    expectFailure(wbmp({0, 2}, {1, 2}), kWbmp, ImageFailure::Unreadable);
    expectFailure(wbmp({0x81, 0x81, 0x81, 0x81, 0x81, 1, 2}, {1, 2}), kWbmp, ImageFailure::Unreadable);
    expectFailure(wbmp({0x8F, 0xFF, 0xFF, 0x7F, 0x8F, 0xFF, 0xFF, 0x7F}, {1, 2}), kWbmp, ImageFailure::TooLarge);
    expectFailure(wbmp({0x90, 0x00, 0x90, 0x00}, {1, 2}), kWbmp, ImageFailure::TooLarge);
  }

  // --- XBM ----------------------------------------------------------------------------------------------------------

  constexpr std::string_view kXbm = "image/x-xbitmap";

  Bytes text(std::string_view value) { return {value.begin(), value.end()}; }

  void xbmReads() {
    // The bits of a byte run from the right; a set bit is black.
    const auto expected = [] {
      std::vector<Pixel> out;
      for (const std::uint16_t row : {0x01A5, 0x03FF}) {
        for (std::size_t x = 0; x < 10; ++x) {
          out.push_back((row >> x & 1) != 0 ? kBlack : kWhite);
        }
      }
      return out;
    }();
    expectPixels(
        text(
            "#define test_width 10\n#define test_height 2\nstatic unsigned char test_bits[] = {\n 0xA5, 0x01, 0xFF, "
            "0x03 };\n"
        ),
        kXbm, 10, 2, expected
    );
    // Hot spot, a signed type, decimal and upper case numbers, comments, and other spacing.
    expectPixels(
        text(
            "/* made by hand */\n#define a_b_width 10\n#define a_b_height 2\n#define a_b_x_hot 3\n#define a_b_y_hot 1\n"
            "static char a_b_bits[] = {\n  0XA5, 1,\n  255,\t0x3 };"
        ),
        "image/x-xbm", 10, 2, expected
    );
  }

  void xbmRefuses() {
    const auto whole =
        text("#define t_width 10\n#define t_height 2\nstatic char t_bits[] = {\n 0xA5, 0x01, 0xFF, 0x03 };\n");
    // The closing brace and what follows it are not part of the picture.
    TEST_CHECK(decode(whole, kXbm).has_value());
    for (std::size_t length = 1; length < whole.size() - 8; ++length) {
      expectFailure(
          Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)), kXbm, ImageFailure::Unreadable
      );
    }
    survivesDamage(whole, kXbm);
    expectFailure(text("#define t_width 10\nstatic char t_bits[] = { 1, 2 };"), kXbm, ImageFailure::Unreadable);
    expectFailure(
        text("#define t_width 0\n#define t_height 2\nstatic char t_bits[] = { 1, 2 };"), kXbm, ImageFailure::Unreadable
    );
    expectFailure(
        text("#define t_width 10\n#define t_height 2\nstatic char t_bits[] = { 1, 2, 3 };"), kXbm,
        ImageFailure::Unreadable
    );
    expectFailure(
        text("#define t_width 10\n#define t_height 2\nstatic char t_bits[] = { 1, 2, 3, 4, 5 };"), kXbm,
        ImageFailure::Unreadable
    );
    expectFailure(
        text("#define t_width 10\n#define t_height 2\nstatic char t_bits[] = { 1, 2, 3, 0x1FF };"), kXbm,
        ImageFailure::Unreadable
    );
    expectFailure(
        text("#define t_width 10\n#define t_height 2\nstatic char t_bits[] = { 1, 2, 3, x };"), kXbm,
        ImageFailure::Unreadable
    );
    // The X10 format has 16-bit values.
    expectFailure(
        text("#define t_width 10\n#define t_height 2\nstatic short t_bits[] = { 0x01A5, 0x03FF };"), kXbm,
        ImageFailure::Unreadable
    );
    expectFailure(
        text("#define t_width 4294967295\n#define t_height 4294967295\nstatic char t_bits[] = { 1 };"), kXbm,
        ImageFailure::TooLarge
    );
    expectFailure(
        text("#define t_width 1500\n#define t_height 1500\nstatic char t_bits[] = { 1 };"), kXbm, ImageFailure::TooLarge
    );
    expectFailure(
        text("#define t_width 800\n#define t_height 800\nstatic char t_bits[] = { 1, 2, 3, 4 };"), kXbm,
        ImageFailure::Unreadable
    );
  }

  // --- XWD ----------------------------------------------------------------------------------------------------------

  constexpr std::string_view kXwd = "image/x-xwindowdump";

  struct Dump {
    std::uint32_t version = 7, format = 2, depth = 24, width = 3, height = 2;
    std::uint32_t byteOrder = 1, bitsPerPixel = 24, perLine = 9, visual = 4;
    std::array<std::uint32_t, 3> masks{0xFF0000, 0x00FF00, 0x0000FF};
    std::vector<std::array<std::uint32_t, 4>> colors; // pixel, red, green, blue
    std::string name = "test";
    Bytes pixels;
  };

  Bytes xwd(const Dump& dump) {
    Bytes out;
    const std::uint32_t headerSize = 100 + static_cast<std::uint32_t>(dump.name.size()) + 1;
    for (const auto word :
         {headerSize,
          dump.version,
          dump.format,
          dump.depth,
          dump.width,
          dump.height,
          0U,
          dump.byteOrder,
          32U,
          1U,
          32U,
          dump.bitsPerPixel,
          dump.perLine,
          dump.visual,
          dump.masks[0],
          dump.masks[1],
          dump.masks[2],
          8U,
          static_cast<std::uint32_t>(dump.colors.size()),
          static_cast<std::uint32_t>(dump.colors.size()),
          dump.width,
          dump.height,
          0U,
          0U,
          0U}) {
      be32(out, word);
    }
    put(out, dump.name);
    out.push_back(0);
    for (const auto& color : dump.colors) {
      be32(out, color[0]);
      for (std::size_t c = 1; c < 4; ++c) {
        be16(out, color[c] * 257);
      }
      out.push_back(7);
      out.push_back(0);
    }
    out.insert(out.end(), dump.pixels.begin(), dump.pixels.end());
    return out;
  }

  // The gradient as `bytesPerPixel` bytes of the value with the masks of `dump`.
  Bytes
  dumpPixels(const Dump& dump, std::size_t bytesPerPixel, std::uint32_t (*pack)(const std::array<std::uint8_t, 3>&)) {
    Bytes out;
    for (std::size_t y = 0; y < 2; ++y) {
      Bytes row;
      for (std::size_t x = 0; x < 3; ++x) {
        const auto value = pack(kGradient[y * 3 + x]);
        for (std::size_t i = 0; i < bytesPerPixel; ++i) {
          const auto shift = dump.byteOrder == 1 ? 8 * (bytesPerPixel - 1 - i) : 8 * i;
          row.push_back(static_cast<std::uint8_t>(value >> shift));
        }
      }
      row.resize(dump.perLine, 0);
      out.insert(out.end(), row.begin(), row.end());
    }
    return out;
  }

  std::uint32_t pack888(const std::array<std::uint8_t, 3>& c) { return c[0] << 16 | c[1] << 8 | c[2]; }
  std::uint32_t pack565(const std::array<std::uint8_t, 3>& c) {
    return (c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3;
  }

  void xwdReads() {
    Dump trueColor;
    trueColor.pixels = dumpPixels(trueColor, 3, pack888);
    expectPixels(xwd(trueColor), kXwd, 3, 2, kOpaque);
    Dump padded = trueColor;
    padded.bitsPerPixel = 32;
    padded.perLine = 12;
    padded.byteOrder = 0; // least significant byte first
    padded.visual = 5;
    padded.pixels = dumpPixels(padded, 4, pack888);
    expectPixels(xwd(padded), kXwd, 3, 2, kOpaque);
    // 16 bits with 5, 6 and 5 bit fields: the largest value is 255.
    Dump small;
    small.bitsPerPixel = 16;
    small.depth = 16;
    small.perLine = 6;
    small.masks = {0xF800, 0x07E0, 0x001F};
    small.pixels = dumpPixels(small, 2, pack565);
    expectPixels(
        xwd(small), kXwd, 3, 2,
        std::array<Pixel, 6>{
            {{255, 0, 0, 255},
             {0, 255, 0, 255},
             {0, 0, 255, 255},
             {8, 20, 25, 255},
             {99, 109, 123, 255},
             {255, 251, 255, 255}}
        }
    );
    // Eight bits and a color map, whose entries name the pixel values they are for.
    Dump indexed;
    indexed.depth = indexed.bitsPerPixel = 8;
    indexed.perLine = 4;
    indexed.visual = 3;
    indexed.masks = {0, 0, 0};
    for (std::uint32_t i = 0; i < 6; ++i) {
      indexed.colors.push_back({10 + i, kGradient[i][0], kGradient[i][1], kGradient[i][2]});
    }
    indexed.pixels = {10, 11, 12, 0, 13, 14, 15, 0};
    expectPixels(xwd(indexed), kXwd, 3, 2, kOpaque);
    // Without colors the values are grays.
    Dump gray = indexed;
    gray.colors.clear();
    gray.visual = 0;
    gray.pixels = {0, 128, 255, 0, 1, 2, 3, 0};
    expectPixels(
        xwd(gray), kXwd, 3, 2,
        std::array<Pixel, 6>{
            {{0, 0, 0, 255}, {128, 128, 128, 255}, {255, 255, 255, 255}, {1, 1, 1, 255}, {2, 2, 2, 255}, {3, 3, 3, 255}}
        }
    );
  }

  void xwdRefuses() {
    Dump trueColor;
    trueColor.pixels = dumpPixels(trueColor, 3, pack888);
    const auto whole = xwd(trueColor);
    truncatedIsDamaged(whole, kXwd, 1);
    survivesDamage(whole, kXwd);
    Dump indexed;
    indexed.depth = indexed.bitsPerPixel = 8;
    indexed.perLine = 4;
    indexed.visual = 3;
    indexed.masks = {0, 0, 0};
    indexed.colors = {{0, 1, 2, 3}, {1, 4, 5, 6}};
    indexed.pixels = {0, 1, 0, 0, 1, 0, 1, 0};
    truncatedIsDamaged(xwd(indexed), kXwd, 1);
    survivesDamage(xwd(indexed), kXwd);
    auto refused = [&](auto change, ImageFailure kind = ImageFailure::Unreadable) {
      Dump dump = trueColor;
      change(dump);
      expectFailure(xwd(dump), kXwd, kind);
    };
    refused([](Dump& d) { d.version = 6; });
    refused([](Dump& d) { d.format = 1; });
    refused([](Dump& d) { d.bitsPerPixel = 12; });
    refused([](Dump& d) { d.masks = {0, 0, 0}; });
    refused([](Dump& d) { d.masks = {0xFF0000, 0x00FF00, 0xFF00FF}; });
    refused([](Dump& d) { d.perLine = 8; });
    refused([](Dump& d) { d.width = 0; });
    refused(
        [](Dump& d) {
          d.width = 0xFFFFFFF0U;
          d.height = 0xFFFFFFF0U;
        },
        ImageFailure::TooLarge
    );
    refused(
        [](Dump& d) {
          d.width = d.height = 1500;
          d.perLine = 4500;
        },
        ImageFailure::TooLarge
    );
    refused([](Dump& d) { d.colors.resize(70000); });
    auto mapped = indexed;
    mapped.pixels = {0, 1, 7, 0, 1, 0, 1, 0}; // a value no entry is for
    expectFailure(xwd(mapped), kXwd, ImageFailure::Unreadable);
    auto small = xwd(trueColor);
    small[3] = 20; // a header size short of the fields
    expectFailure(small, kXwd, ImageFailure::Unreadable);
  }
} // namespace

int main() {
  wbmpReads();
  wbmpRefuses();
  xbmReads();
  xbmRefuses();
  xwdReads();
  xwdRefuses();
  std::println("own-picture-bitmap: all checks passed");
  return 0;
}
