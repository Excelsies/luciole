#pragma once

#include "own_picture_table.h"

// Small valid files of the formats with binary headers, and where each number of the header sits, for the boundary
// table.
namespace luciole::test::own::table {
  inline Field field(std::string name, std::size_t offset, unsigned width, bool size = false) {
    return {std::move(name), offset, width, size};
  }

  inline void number(Bytes& out, std::size_t offset, std::uint64_t value, unsigned width, bool bigEndian) {
    if (out.size() < offset + width) {
      out.resize(offset + width);
    }
    patch(out, {"", offset, width}, value, bigEndian);
  }

  inline Binary farbfeld() {
    Bytes out;
    put(out, "farbfeld");
    be32(out, 2);
    be32(out, 1);
    fill(out, 16);
    return {"farbfeld", "image/x-farbfeld", out, true, {field("width", 8, 4, true), field("height", 12, 4, true)}};
  }

  inline std::vector<Field> pcxFields() {
    std::vector<Field> fields{field("version", 1, 1),     field("encoding", 2, 1),      field("bits", 3, 1, true),
                              field("xmin", 4, 2, true),  field("ymin", 6, 2, true),    field("xmax", 8, 2, true),
                              field("ymax", 10, 2, true), field("planes", 65, 1, true), field("perLine", 66, 2, true)};
    for (std::size_t i = 0; i < 48; i += 7) {
      fields.push_back(field("color" + std::to_string(i), 16 + i, 1));
    }
    return fields;
  }

  // A header of `bits`, `planes`, a size and the bytes of a line, then `data`.
  inline Bytes
  pcx(unsigned bits, unsigned planes, unsigned width, unsigned height, unsigned perLine, const Bytes& data) {
    Bytes out(128);
    out[0] = 10;
    out[1] = 5;
    out[2] = 1;
    out[3] = static_cast<std::uint8_t>(bits);
    number(out, 8, width - 1, 2, false);
    number(out, 10, height - 1, 2, false);
    out[65] = static_cast<std::uint8_t>(planes);
    number(out, 66, perLine, 2, false);
    for (std::size_t i = 0; i < 48; ++i) {
      out[16 + i] = static_cast<std::uint8_t>(i * 5);
    }
    out.insert(out.end(), data.begin(), data.end());
    return out;
  }

  inline std::vector<Binary> pcxFiles() {
    std::vector<Binary> files;
    Bytes runs;
    for (int i = 0; i < 6; ++i) { // three planes of two rows, each a run of four
      runs.push_back(0xC4);
      runs.push_back(static_cast<std::uint8_t>(0x20 + i));
    }
    files.push_back({"pcx rgb runs", "image/vnd.zbrush.pcx", pcx(8, 3, 4, 2, 4, runs), false, pcxFields()});
    Bytes literals;
    fill(literals, 24, 0x10);
    files.push_back({"pcx rgb literals", "image/vnd.zbrush.pcx", pcx(8, 3, 4, 2, 4, literals), false, pcxFields()});
    Bytes four;
    fill(four, 4, 0x11);
    files.push_back({"pcx 4 bits", "image/vnd.zbrush.pcx", pcx(4, 1, 4, 2, 2, four), false, pcxFields()});
    Bytes indexes;
    fill(indexes, 8, 0x01);
    indexes.push_back(0x0C);
    fill(indexes, 768, 0x00);
    files.push_back({"pcx palette", "image/vnd.zbrush.pcx", pcx(8, 1, 4, 2, 4, indexes), false, pcxFields()});
    Bytes planes;
    fill(planes, 16, 0x33);
    files.push_back({"pcx 1 bit planes", "image/vnd.zbrush.pcx", pcx(1, 4, 8, 2, 2, planes), false, pcxFields()});
    return files;
  }

  inline std::vector<Field> sgiFields() {
    return {field("magic", 0, 2),           field("storage", 2, 1),     field("bytesPerChannel", 3, 1, true),
            field("dimension", 4, 2),       field("width", 6, 2, true), field("height", 8, 2, true),
            field("channels", 10, 2, true), field("colorMap", 104, 4)};
  }

  inline std::vector<Binary> sgiFiles() {
    std::vector<Binary> files;
    for (const unsigned bytesPerChannel : {1U, 2U}) {
      Bytes out(512);
      number(out, 0, 474, 2, true);
      out[3] = static_cast<std::uint8_t>(bytesPerChannel);
      number(out, 4, 3, 2, true);
      number(out, 6, 2, 2, true);
      number(out, 8, 2, 2, true);
      number(out, 10, 3, 2, true);
      fill(out, 12 * bytesPerChannel);
      files.push_back({"sgi verbatim " + std::to_string(bytesPerChannel), "image/x-sgi", out, true, sgiFields()});
    }
    Bytes rle(512);
    number(rle, 0, 474, 2, true);
    rle[2] = 1;
    rle[3] = 1;
    number(rle, 4, 3, 2, true);
    number(rle, 6, 2, 2, true);
    number(rle, 8, 2, 2, true);
    number(rle, 10, 3, 2, true);
    for (std::uint32_t row = 0; row < 6; ++row) {
      be32(rle, 560 + 4 * row);
    }
    for (std::uint32_t row = 0; row < 6; ++row) {
      be32(rle, 4);
    }
    for (std::uint32_t row = 0; row < 6; ++row) {
      rle.insert(rle.end(), {0x82, static_cast<std::uint8_t>(0x20 + row), 0x40, 0x00});
    }
    auto fields = sgiFields();
    fields.push_back(field("start0", 512, 4));
    fields.push_back(field("start5", 532, 4));
    fields.push_back(field("length0", 536, 4));
    fields.push_back(field("length5", 556, 4));
    files.push_back({"sgi rle", "image/x-sgi", rle, true, fields});
    return files;
  }

  inline Bytes
  sun(std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t type, std::uint32_t mapType,
      const Bytes& map, const Bytes& data) {
    Bytes out;
    for (const auto word :
         {0x59A66A95U, width, height, depth, 0U, type, mapType, static_cast<std::uint32_t>(map.size())}) {
      be32(out, word);
    }
    out.insert(out.end(), map.begin(), map.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
  }

  inline std::vector<Binary> sunFiles() {
    const std::vector<Field> fields{field("magic", 0, 4),        field("width", 4, 4, true),
                                    field("height", 8, 4, true), field("depth", 12, 4, true),
                                    field("length", 16, 4),      field("type", 20, 4),
                                    field("mapType", 24, 4),     field("mapLength", 28, 4, true)};
    std::vector<Binary> files;
    Bytes rgb;
    fill(rgb, 12);
    files.push_back({"sun 24 bits", "image/x-cmu-raster", sun(2, 2, 24, 1, 0, {}, rgb), true, fields});
    Bytes mono;
    fill(mono, 4);
    files.push_back({"sun 1 bit", "image/x-cmu-raster", sun(8, 2, 1, 1, 0, {}, mono), true, fields});
    files.push_back({"sun 32 bits", "image/x-cmu-raster", sun(2, 2, 32, 3, 0, {}, Bytes(16, 0x44)), true, fields});
    files.push_back(
        {"sun indexed", "image/x-cmu-raster", sun(2, 2, 8, 1, 1, {1, 2, 3, 4, 5, 6}, {0, 1, 1, 0}), true, fields}
    );
    const Bytes runs{0x80, 3, 5, 0x80, 3, 6};
    files.push_back({"sun run length", "image/x-cmu-raster", sun(4, 2, 8, 2, 0, {}, runs), true, fields});
    return files;
  }

  inline std::vector<Binary> wbmpFiles() {
    Bytes single{0, 0, 8, 2};
    fill(single, 2);
    Bytes multi{0, 0, 0x81, 0x00, 0x02};
    fill(multi, 32);
    return {
        {"wbmp one byte sizes",
         "image/vnd.wap.wbmp",
         single,
         true,
         {field("type", 0, 1), field("fixed", 1, 1), field("width", 2, 1, true), field("height", 3, 1, true)}},
        {"wbmp two byte width",
         "image/vnd.wap.wbmp",
         multi,
         true,
         {field("type", 0, 1), field("fixed", 1, 1), field("width1", 2, 1, true), field("width2", 3, 1, true),
          field("height", 4, 1, true)}},
    };
  }

  struct Dump {
    std::uint32_t width = 2, height = 2, byteOrder = 1, bitsPerPixel = 32, perLine = 8, visual = 4;
    std::array<std::uint32_t, 3> masks{0xFF0000, 0x00FF00, 0x0000FF};
    std::vector<std::array<std::uint32_t, 4>> colors = {}; // NOLINT(readability-redundant-member-init): tables omit it.
    Bytes pixels;
  };

  inline Binary xwd(std::string name, const Dump& dump) {
    Bytes out;
    for (const auto word :
         {100U,
          7U,
          2U,
          24U,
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
    for (const auto& color : dump.colors) {
      be32(out, color[0]);
      for (std::size_t c = 1; c < 4; ++c) {
        be16(out, color[c]);
      }
      be16(out, 0);
    }
    out.insert(out.end(), dump.pixels.begin(), dump.pixels.end());
    std::vector<Field> fields;
    const std::array<std::string_view, 19> names{"headerSize",   "version",        "format",    "depth",
                                                 "width",        "height",         "xoffset",   "byteOrder",
                                                 "bitmapUnit",   "bitmapBitOrder", "bitmapPad", "bitsPerPixel",
                                                 "bytesPerLine", "visualClass",    "redMask",   "greenMask",
                                                 "blueMask",     "bitsPerRgb",     "mapEntries"};
    for (std::size_t i = 0; i < names.size(); ++i) {
      const bool size = names[i] == "width"
          || names[i] == "height"
          || names[i] == "bitsPerPixel"
          || names[i] == "bytesPerLine"
          || names[i] == "headerSize";
      fields.push_back(field(std::string(names[i]), 4 * i, 4, size));
    }
    fields.push_back(field("colors", 4 * 19, 4, true));
    for (std::size_t i = 0; i < dump.colors.size() && i < 2; ++i) {
      fields.push_back(field("entry" + std::to_string(i) + ".pixel", 100 + 12 * i, 4));
      fields.push_back(field("entry" + std::to_string(i) + ".red", 104 + 12 * i, 2));
      fields.push_back(field("entry" + std::to_string(i) + ".blue", 108 + 12 * i, 2));
    }
    return {std::move(name), "image/x-xwindowdump", out, true, fields};
  }

  inline std::vector<Binary> xwdFiles() {
    std::vector<Binary> files;
    Bytes pixels;
    fill(pixels, 16);
    files.push_back(xwd("xwd 32 bits", {.pixels = pixels}));
    fill(pixels, 8);
    files.push_back(
        xwd("xwd 24 bits", {.bitsPerPixel = 24, .perLine = 6, .pixels = Bytes(pixels.begin(), pixels.begin() + 12)})
    );
    files.push_back(
        xwd("xwd 16 bits",
            {.bitsPerPixel = 16,
             .perLine = 4,
             .masks = {0xF800, 0x07E0, 0x001F},
             .pixels = Bytes(pixels.begin(), pixels.begin() + 8)})
    );
    files.push_back(
        xwd("xwd mapped",
            {.bitsPerPixel = 8,
             .perLine = 2,
             .visual = 3,
             .colors = {{0, 0xFFFF, 0, 0}, {1, 0, 0xFFFF, 0x8000}},
             .pixels = {0, 1, 1, 0}})
    );
    return files;
  }

  inline std::vector<Field> dpxFields() {
    return {field("magic", 0, 4),          field("elements", 770, 2),   field("width", 772, 4, true),
            field("height", 776, 4, true), field("descriptor", 800, 1), field("depth", 803, 1, true),
            field("packing", 804, 2),      field("encoding", 806, 2),   field("offset", 808, 4, true),
            field("padding", 812, 4, true)};
  }

  inline Binary
  dpx(std::string name, bool bigEndian, unsigned descriptor, unsigned depth, unsigned packing, unsigned rowBytes) {
    Bytes out(820);
    number(out, 0, bigEndian ? 0x53445058 : 0x58504453, 4, true);
    number(out, 770, 1, 2, bigEndian);
    number(out, 772, 2, 4, bigEndian);
    number(out, 776, 2, 4, bigEndian);
    out[800] = static_cast<std::uint8_t>(descriptor);
    out[803] = static_cast<std::uint8_t>(depth);
    number(out, 804, packing, 2, bigEndian);
    number(out, 808, 820, 4, bigEndian);
    fill(out, 2 * rowBytes);
    return {std::move(name), "image/dpx", out, bigEndian, dpxFields()};
  }

  inline std::vector<Binary> dpxFiles() {
    return {
        dpx("dpx 8 bit rgb", true, 50, 8, 0, 8),
        dpx("dpx 10 bit rgba", false, 51, 10, 1, 12),
        dpx("dpx 10 bit rgb", true, 50, 10, 2, 8),
        dpx("dpx 16 bit luma", true, 6, 16, 0, 4),
    };
  }
} // namespace luciole::test::own::table
