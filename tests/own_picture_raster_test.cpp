#include "own_picture_support.h"

#include <print>
#include <vector>

// PCX, SGI and Sun raster: the readers of the application's own for three raster formats of old workstations.
namespace {
  using namespace luciole::test::own;
  using luciole::ImageFailure;

  // A 3 x 2 picture all formats here are given: the first row is the top.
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

  // --- PCX ----------------------------------------------------------------------------------------------------------

  constexpr std::string_view kPcx = "image/vnd.zbrush.pcx";

  void pcxRun(Bytes& out, const Bytes& row) {
    for (std::size_t i = 0; i < row.size();) {
      std::size_t run = 1;
      while (i + run < row.size() && row[i + run] == row[i] && run < 63) {
        ++run;
      }
      if (run > 1 || row[i] >= 0xC0) {
        out.push_back(static_cast<std::uint8_t>(0xC0 | run));
      }
      out.push_back(row[i]);
      i += run;
    }
  }

  Bytes
  pcxHeader(std::uint8_t bits, std::uint16_t width, std::uint16_t height, std::uint8_t planes, std::uint16_t perLine) {
    Bytes out{10, 5, 1, bits};
    le16(out, 0);
    le16(out, 0);
    le16(out, width - 1U);
    le16(out, height - 1U);
    le16(out, 72);
    le16(out, 72);
    out.resize(64, 0); // the 16-color palette follows
    out.push_back(0);
    out.push_back(planes);
    le16(out, perLine);
    le16(out, 1);
    out.resize(128, 0);
    return out;
  }

  // Some encoders state a line of an odd number of bytes: the rows then have no pad byte.
  Bytes pcxPlanes(std::uint8_t planes, std::uint16_t perLine = 4) {
    auto out = pcxHeader(8, 3, 2, planes, perLine);
    for (std::size_t y = 0; y < 2; ++y) {
      for (std::size_t plane = 0; plane < planes; ++plane) {
        Bytes row;
        for (std::size_t x = 0; x < 3; ++x) {
          row.push_back(plane < 3 ? kGradient[y * 3 + x][plane] : static_cast<std::uint8_t>(200 + x));
        }
        row.resize(perLine, 0);
        pcxRun(out, row);
      }
    }
    return out;
  }

  void pcxReads() {
    expectPixels(pcxPlanes(3), kPcx, 3, 2, kOpaque);
    expectPixels(pcxPlanes(3, 3), kPcx, 3, 2, kOpaque);
    auto alpha = kOpaque;
    for (std::size_t i = 0; i < 6; ++i) {
      alpha[i][3] = static_cast<std::uint8_t>(200 + i % 3);
    }
    expectPixels(pcxPlanes(4), "image/x-pcx", 3, 2, alpha);
    // One plane of 8 bits: indexes into the 256 colors that end the file, after a marker.
    auto indexed = pcxHeader(8, 3, 2, 1, 4);
    for (const std::uint8_t row : {0, 1}) {
      pcxRun(
          indexed,
          {static_cast<std::uint8_t>(row * 3), static_cast<std::uint8_t>(row * 3 + 1),
           static_cast<std::uint8_t>(row * 3 + 2), 0}
      );
    }
    indexed.push_back(0x0C);
    for (std::size_t i = 0; i < 256; ++i) {
      const auto& color = i < 6 ? kGradient[i] : std::array<std::uint8_t, 3>{0, 0, 0};
      indexed.insert(indexed.end(), color.begin(), color.end());
    }
    expectPixels(indexed, kPcx, 3, 2, kOpaque);
    // One bit a pixel: 0 black, 1 white; ten pixels in two bytes a row.
    auto mono = pcxHeader(1, 10, 2, 1, 2);
    pcxRun(mono, {0xA5, 0x40});
    pcxRun(mono, {0xFF, 0xC0});
    std::vector<Pixel> expected;
    for (const std::uint8_t byte : {0xA5, 0x40}) {
      for (int bit = 7; bit >= 0 && expected.size() < 10; --bit) {
        const auto value = static_cast<std::uint8_t>((byte >> bit & 1) * 255);
        expected.push_back({value, value, value, 255});
      }
    }
    for (int i = 0; i < 10; ++i) {
      expected.push_back({255, 255, 255, 255});
    }
    expectPixels(mono, kPcx, 10, 2, expected);
    // Four bits a pixel: the 16 colors of the header.
    auto sixteen = pcxHeader(4, 3, 1, 1, 2);
    for (std::size_t i = 0; i < 3; ++i) {
      sixteen[16 + 3 * (i + 1)] = static_cast<std::uint8_t>(40 * (i + 1));
      sixteen[16 + 3 * (i + 1) + 1] = static_cast<std::uint8_t>(41 * (i + 1));
      sixteen[16 + 3 * (i + 1) + 2] = static_cast<std::uint8_t>(42 * (i + 1));
    }
    pcxRun(sixteen, {0x12, 0x30});
    expectPixels(
        sixteen, kPcx, 3, 1, std::array<Pixel, 3>{{{40, 41, 42, 255}, {80, 82, 84, 255}, {120, 123, 126, 255}}}
    );
    // Four planes of one bit: the bits of a plane are bit k of the index.
    auto planar = pcxHeader(1, 4, 1, 4, 2);
    planar[16 + 3 * 5] = 90;
    planar[16 + 3 * 5 + 1] = 91;
    planar[16 + 3 * 5 + 2] = 92;
    for (const std::uint8_t plane : {0x80, 0x00, 0x80, 0x00}) {
      pcxRun(planar, {plane, 0});
    }
    expectPixels(
        planar, kPcx, 4, 1, std::array<Pixel, 4>{{{90, 91, 92, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}, {0, 0, 0, 255}}}
    );
  }

  void pcxRefuses() {
    truncatedIsDamaged(pcxPlanes(3), kPcx, 1);
    survivesDamage(pcxPlanes(3), kPcx);
    survivesDamage(pcxPlanes(4), kPcx);
    auto raw = pcxPlanes(3);
    raw[2] = 0; // not run-length coded
    expectFailure(raw, kPcx, ImageFailure::Unreadable);
    auto backwards = pcxPlanes(3);
    backwards[8] = 0;
    backwards[4] = 9; // xmax below xmin
    expectFailure(backwards, kPcx, ImageFailure::Unreadable);
    auto bits = pcxPlanes(3);
    bits[3] = 3; // three bits a pixel
    expectFailure(bits, kPcx, ImageFailure::Unreadable);
    auto narrow = pcxPlanes(3);
    narrow[66] = 2; // two bytes cannot hold three pixels
    expectFailure(narrow, kPcx, ImageFailure::Unreadable);
    auto huge = pcxHeader(8, 40000, 40000, 3, 40000);
    pcxRun(huge, {1, 2, 3});
    expectFailure(huge, kPcx, ImageFailure::TooLarge);
    // A run of 63 bytes cannot make up for a missing byte: 1000 x 1000 pixels from a few bytes.
    auto bomb = pcxHeader(8, 1000, 1000, 1, 1000);
    pcxRun(bomb, Bytes(63, 7));
    expectFailure(bomb, kPcx, ImageFailure::Unreadable);
    // A palette marker without its 768 bytes.
    auto short_palette = pcxHeader(8, 3, 2, 1, 4);
    pcxRun(short_palette, {0, 1, 2, 0});
    pcxRun(short_palette, {3, 4, 5, 0});
    short_palette.push_back(0x0C);
    short_palette.resize(short_palette.size() + 100);
    expectFailure(short_palette, kPcx, ImageFailure::Unreadable);
  }

  // --- SGI ----------------------------------------------------------------------------------------------------------

  constexpr std::string_view kSgi = "image/x-sgi";

  Bytes sgiHeader(
      bool rle, std::uint8_t bytesPerChannel, std::uint16_t dimension, std::uint16_t width, std::uint16_t height,
      std::uint16_t channels
  ) {
    Bytes out;
    be16(out, 474);
    out.push_back(rle ? 1 : 0);
    out.push_back(bytesPerChannel);
    be16(out, dimension);
    be16(out, width);
    be16(out, height);
    be16(out, channels);
    be32(out, 0);
    be32(out, bytesPerChannel == 1 ? 255 : 65535);
    out.resize(512, 0);
    return out;
  }

  // The value of channel c at (x, y): a gradient channel, or a fourth one of its own.
  std::uint8_t sgiValue(std::size_t channel, std::size_t pixel) {
    return channel < 3 ? kGradient[pixel][channel] : static_cast<std::uint8_t>(50 + pixel * 20);
  }

  void sgiSample(Bytes& out, std::uint8_t bytes, std::uint8_t value) {
    if (bytes == 2) {
      out.push_back(value);
    }
    out.push_back(value);
  }

  Bytes sgiVerbatim(std::uint8_t bytes, std::uint16_t channels) {
    auto out = sgiHeader(false, bytes, channels == 1 ? 2 : 3, 3, 2, channels);
    for (std::size_t c = 0; c < channels; ++c) {
      for (std::size_t y = 2; y > 0; --y) { // the bottom row first
        for (std::size_t x = 0; x < 3; ++x) {
          sgiSample(out, bytes, sgiValue(c, (y - 1) * 3 + x));
        }
      }
    }
    return out;
  }

  // One scanline: a literal run for the whole row, or runs where the values repeat.
  void sgiRow(Bytes& out, std::uint8_t bytes, const std::vector<std::uint8_t>& values, bool runs) {
    const auto count = [&](std::size_t n) { return static_cast<std::uint8_t>(n); };
    if (runs) {
      for (std::size_t i = 0; i < values.size();) {
        std::size_t run = 1;
        while (i + run < values.size() && values[i + run] == values[i]) {
          ++run;
        }
        if (bytes == 2) {
          be16(out, count(run));
          be16(out, static_cast<std::uint32_t>(values[i]) << 8 | values[i]);
        } else {
          out.push_back(count(run));
          out.push_back(values[i]);
        }
        i += run;
      }
    } else {
      if (bytes == 2) {
        be16(out, 0x80 | values.size());
      } else {
        out.push_back(static_cast<std::uint8_t>(0x80 | values.size()));
      }
      for (const auto value : values) {
        sgiSample(out, bytes, value);
      }
    }
    if (bytes == 2) {
      be16(out, 0);
    } else {
      out.push_back(0);
    }
  }

  Bytes sgiRle(std::uint8_t bytes, std::uint16_t channels) {
    auto out = sgiHeader(true, bytes, 3, 3, 2, channels);
    Bytes data;
    std::vector<std::uint32_t> starts, lengths;
    const auto table = 2 * 4 * 2 * channels;
    for (std::size_t c = 0; c < channels; ++c) {
      for (std::size_t y = 2; y > 0; --y) {
        std::vector<std::uint8_t> values;
        values.reserve(3);
        for (std::size_t x = 0; x < 3; ++x) {
          values.push_back(sgiValue(c, (y - 1) * 3 + x));
        }
        const auto before = data.size();
        sgiRow(data, bytes, values, (c + y) % 2 == 0);
        starts.push_back(static_cast<std::uint32_t>(512 + table + before));
        lengths.push_back(static_cast<std::uint32_t>(data.size() - before));
      }
    }
    for (const auto start : starts) {
      be32(out, start);
    }
    for (const auto length : lengths) {
      be32(out, length);
    }
    out.insert(out.end(), data.begin(), data.end());
    return out;
  }

  void sgiReads() {
    expectPixels(sgiVerbatim(1, 3), kSgi, 3, 2, kOpaque);
    expectPixels(sgiVerbatim(2, 3), kSgi, 3, 2, kOpaque);
    expectPixels(sgiRle(1, 3), kSgi, 3, 2, kOpaque);
    expectPixels(sgiRle(2, 3), "image/sgi", 3, 2, kOpaque);
    auto alpha = kOpaque;
    for (std::size_t i = 0; i < 6; ++i) {
      alpha[i][3] = static_cast<std::uint8_t>(50 + i * 20);
    }
    expectPixels(sgiVerbatim(1, 4), kSgi, 3, 2, alpha);
    expectPixels(sgiRle(1, 4), kSgi, 3, 2, alpha);
    expectPixels(sgiRle(2, 4), kSgi, 3, 2, alpha);
    // Gray: one channel, and with alpha two.
    const std::array<Pixel, 6> gray{
        {{255, 255, 255, 255},
         {0, 0, 0, 255},
         {0, 0, 0, 255},
         {10, 10, 10, 255},
         {100, 100, 100, 255},
         {250, 250, 250, 255}}
    };
    expectPixels(sgiVerbatim(1, 1), kSgi, 3, 2, gray);
    auto two = sgiHeader(false, 1, 3, 3, 2, 2);
    for (const std::uint8_t channel : {0, 1}) {
      for (std::size_t y = 0; y < 2; ++y) {
        for (std::size_t x = 0; x < 3; ++x) {
          two.push_back(channel == 0 ? static_cast<std::uint8_t>(y * 30 + x) : static_cast<std::uint8_t>(200 - y));
        }
      }
    }
    expectPixels(
        two, kSgi, 3, 2,
        std::array<Pixel, 6>{
            {{30, 30, 30, 199}, {31, 31, 31, 199}, {32, 32, 32, 199}, {0, 0, 0, 200}, {1, 1, 1, 200}, {2, 2, 2, 200}}
        }
    );
  }

  void sgiRefuses() {
    for (const auto& whole : {sgiVerbatim(1, 3), sgiVerbatim(2, 4), sgiRle(1, 3), sgiRle(2, 4)}) {
      truncatedIsDamaged(whole, kSgi, 1);
      survivesDamage(whole, kSgi);
    }
    auto colormap = sgiVerbatim(1, 3);
    colormap[107] = 3; // the color map field: a screen map, not a picture
    expectFailure(colormap, kSgi, ImageFailure::Unreadable);
    auto bytes = sgiVerbatim(1, 3);
    bytes[3] = 3; // three bytes a channel
    expectFailure(bytes, kSgi, ImageFailure::Unreadable);
    auto channels = sgiVerbatim(1, 3);
    channels[11] = 5;
    expectFailure(channels, kSgi, ImageFailure::Unreadable);
    auto outside = sgiRle(1, 3);
    outside[512 + 3] = 0xFF;
    outside[512 + 2] = 0xFF; // a scanline that starts beyond the file
    expectFailure(outside, kSgi, ImageFailure::Unreadable);
    auto huge = sgiHeader(false, 1, 3, 65535, 65535, 4);
    huge.resize(1000);
    expectFailure(huge, kSgi, ImageFailure::TooLarge);
    auto zero = sgiHeader(false, 1, 2, 0, 5, 1);
    expectFailure(zero, kSgi, ImageFailure::Unreadable);
  }

  // --- Sun raster ---------------------------------------------------------------------------------------------------

  constexpr std::string_view kSun = "image/x-cmu-raster";

  Bytes sunHeader(
      std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t length, std::uint32_t type,
      std::uint32_t mapType, std::uint32_t mapLength
  ) {
    Bytes out;
    for (const auto value : {0x59A66A95U, width, height, depth, length, type, mapType, mapLength}) {
      be32(out, value);
    }
    return out;
  }

  // Rows of the picture in `depth` bits, each padded to a whole number of 16-bit words.
  Bytes sunRows(std::uint32_t depth, bool bgr, bool pad) {
    Bytes out;
    for (std::size_t y = 0; y < 2; ++y) {
      Bytes row;
      for (std::size_t x = 0; x < 3; ++x) {
        const auto& color = kGradient[y * 3 + x];
        if (pad) {
          row.push_back(0);
        }
        if (bgr) {
          row.insert(row.end(), {color[2], color[1], color[0]});
        } else {
          row.insert(row.end(), color.begin(), color.end());
        }
      }
      (void)depth;
      if (row.size() % 2) {
        row.push_back(0);
      }
      out.insert(out.end(), row.begin(), row.end());
    }
    return out;
  }

  Bytes sunRle(const Bytes& rows) {
    Bytes out;
    for (std::size_t i = 0; i < rows.size();) {
      std::size_t run = 1;
      while (i + run < rows.size() && rows[i + run] == rows[i] && run < 256) {
        ++run;
      }
      if (run > 2 || rows[i] == 0x80) {
        out.insert(out.end(), {0x80, static_cast<std::uint8_t>(run - 1), rows[i]});
        i += run;
      } else {
        out.push_back(rows[i]);
        ++i;
      }
    }
    return out;
  }

  Bytes
  sun(std::uint32_t depth, std::uint32_t type, const Bytes& body, std::uint32_t mapType = 0, const Bytes& map = {}) {
    auto out = sunHeader(
        3, 2, depth, static_cast<std::uint32_t>(body.size()), type, mapType, static_cast<std::uint32_t>(map.size())
    );
    out.insert(out.end(), map.begin(), map.end());
    out.insert(out.end(), body.begin(), body.end());
    return out;
  }

  void sunReads() {
    expectPixels(sun(24, 1, sunRows(24, true, false)), kSun, 3, 2, kOpaque);  // standard: blue, green, red
    expectPixels(sun(24, 3, sunRows(24, false, false)), kSun, 3, 2, kOpaque); // RGB order
    expectPixels(sun(32, 3, sunRows(32, false, true)), kSun, 3, 2, kOpaque);
    auto padded = sunRows(32, true, true);
    expectPixels(sun(32, 1, padded), kSun, 3, 2, kOpaque);
    expectPixels(sun(32, 2, sunRle(padded)), kSun, 3, 2, kOpaque);
    // Eight bits: gray without a map, colors with one (all reds, then all greens, then all blues).
    const Bytes indexes{0, 1, 2, 0, 3, 4, 5, 0};
    Bytes map;
    for (std::size_t channel = 0; channel < 3; ++channel) {
      for (std::size_t i = 0; i < 6; ++i) {
        map.push_back(kGradient[i][channel]);
      }
    }
    expectPixels(sun(8, 1, indexes, 1, map), kSun, 3, 2, kOpaque);
    expectPixels(sun(8, 2, sunRle(indexes), 1, map), kSun, 3, 2, kOpaque);
    expectPixels(
        sun(8, 1, Bytes{0, 128, 255, 0, 1, 2, 3, 0}), kSun, 3, 2,
        std::array<Pixel, 6>{
            {{0, 0, 0, 255}, {128, 128, 128, 255}, {255, 255, 255, 255}, {1, 1, 1, 255}, {2, 2, 2, 255}, {3, 3, 3, 255}}
        }
    );
    // One bit: a set bit is black.
    expectPixels(
        sun(1, 1, Bytes{0xA0, 0x00, 0x40, 0x00}), kSun, 3, 2,
        std::array<Pixel, 6>{
            {{0, 0, 0, 255},
             {255, 255, 255, 255},
             {0, 0, 0, 255},
             {255, 255, 255, 255},
             {0, 0, 0, 255},
             {255, 255, 255, 255}}
        }
    );
    // The length field of an old file may be 0.
    auto noLength = sun(24, 1, sunRows(24, true, false));
    noLength[16] = noLength[17] = noLength[18] = noLength[19] = 0;
    expectPixels(noLength, kSun, 3, 2, kOpaque);
  }

  void sunRefuses() {
    for (const auto& whole :
         {sun(24, 1, sunRows(24, true, false)), sun(32, 2, sunRle(sunRows(32, true, true))),
          sun(8, 1, Bytes{0, 128, 255, 0, 1, 2, 3, 0})}) {
      truncatedIsDamaged(whole, kSun, 1);
      survivesDamage(whole, kSun);
    }
    expectFailure(sun(16, 1, Bytes(16)), kSun, ImageFailure::Unreadable);
    expectFailure(sun(24, 4, Bytes(16)), kSun, ImageFailure::Unreadable);
    expectFailure(sun(24, 1, Bytes(16), 2, Bytes(6)), kSun, ImageFailure::Unreadable);
    auto huge = sunHeader(0xFFFFFFF0U, 0xFFFFFFF0U, 24, 0, 1, 0, 0);
    huge.resize(100);
    expectFailure(huge, kSun, ImageFailure::TooLarge);
    auto bomb = sunHeader(1000, 1000, 8, 0, 2, 0, 0);
    bomb.insert(bomb.end(), {0x80, 0xFF, 7});
    expectFailure(bomb, kSun, ImageFailure::Unreadable);
    auto mapped = sun(8, 1, Bytes{0, 9, 2, 0, 3, 4, 5, 0}, 1, Bytes(6, 1)); // an index past the map
    expectFailure(mapped, kSun, ImageFailure::Unreadable);
  }
} // namespace

int main() {
  pcxReads();
  pcxRefuses();
  sgiReads();
  sgiRefuses();
  sunReads();
  sunRefuses();
  std::println("own-picture-raster: all checks passed");
  return 0;
}
