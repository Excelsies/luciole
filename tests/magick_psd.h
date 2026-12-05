#pragma once

#include "own_picture_support.h"

#include <algorithm>
#include <array>
#include <cstdint>

// Photoshop files with layers, built by hand: every layer is as large as the canvas and one color, packed with the
// run-length coding, so a file of 4,000 x 3,000 pixels and twelve layers is a few megabytes.
namespace luciole::test::magick {
  namespace own = luciole::test::own;

  // The color of the merged image of the files below.
  inline constexpr std::array<std::uint8_t, 4> kMergedColor{200, 100, 50, 255};

  // `length` bytes of `value`: packets of one run each, 128 bytes at most.
  inline void packRun(own::Bytes& out, std::uint32_t length, std::uint8_t value) {
    for (std::uint32_t left = length; left > 0;) {
      const auto run = std::min<std::uint32_t>(left, 128);
      out.push_back(run == 1 ? 0 : static_cast<std::uint8_t>(257 - run));
      out.push_back(value);
      left -= run;
    }
  }

  // The data of `channels` planes of `height` rows of `bytesPerRow` bytes, each plane one value: a table of the packed
  // row lengths, then the rows.
  inline void packedPlanes(
      own::Bytes& out, std::uint32_t height, std::uint32_t bytesPerRow, const std::array<std::uint8_t, 4>& values,
      int channels
  ) {
    own::Bytes row;
    for (int channel = 0; channel < channels; ++channel) {
      row.clear();
      packRun(row, bytesPerRow, values.at(static_cast<std::size_t>(channel)));
      for (std::uint32_t y = 0; y < height; ++y) {
        own::be16(out, static_cast<std::uint32_t>(row.size()));
      }
    }
    for (int channel = 0; channel < channels; ++channel) {
      row.clear();
      packRun(row, bytesPerRow, values.at(static_cast<std::size_t>(channel)));
      for (std::uint32_t y = 0; y < height; ++y) {
        out.insert(out.end(), row.begin(), row.end());
      }
    }
  }

  // A Photoshop file of `width` x `height` pixels at 8 or 16 bits, RGB with `channels` 3 or 4 (the fourth is alpha),
  // whose merged image is kMergedColor and which holds `layers` layers, each canvas-sized RGB of its own color.
  inline own::Bytes layeredPsd(std::uint32_t width, std::uint32_t height, int layers, int bits = 8, int channels = 3) {
    own::Bytes out;
    own::put(out, "8BPS");
    own::be16(out, 1);
    out.insert(out.end(), 6, 0);
    own::be16(out, static_cast<std::uint32_t>(channels));
    own::be32(out, height);
    own::be32(out, width);
    own::be16(out, static_cast<std::uint32_t>(bits));
    own::be16(out, 3); // RGB
    own::be32(out, 0); // color mode data
    own::be32(out, 0); // image resources
    if (layers == 0) {
      own::be32(out, 0);
    } else {
      own::Bytes records, planes;
      for (int layer = 0; layer < layers; ++layer) {
        own::be32(records, 0);
        own::be32(records, 0);
        own::be32(records, height);
        own::be32(records, width);
        own::be16(records, 3);
        for (int channel = 0; channel < 3; ++channel) {
          own::Bytes plane;
          own::be16(plane, 1); // run-length coded
          packedPlanes(
              plane, height, width * static_cast<std::uint32_t>(bits / 8),
              {static_cast<std::uint8_t>((40 * layer + 30 * channel) % 256), 0, 0, 0}, 1
          );
          own::be16(records, static_cast<std::uint32_t>(channel));
          own::be32(records, static_cast<std::uint32_t>(plane.size()));
          planes.insert(planes.end(), plane.begin(), plane.end());
        }
        own::put(records, "8BIMnorm");
        records.insert(records.end(), {255, 0, 0, 0});
        own::be32(records, 12); // extra data: no mask, no blending ranges, a name of one character
        own::be32(records, 0);
        own::be32(records, 0);
        records.insert(records.end(), {1, 'L', 0, 0});
      }
      own::Bytes info;
      own::be16(info, static_cast<std::uint32_t>(layers));
      info.insert(info.end(), records.begin(), records.end());
      info.insert(info.end(), planes.begin(), planes.end());
      if (info.size() % 2 != 0) {
        info.push_back(0);
      }
      own::be32(out, static_cast<std::uint32_t>(info.size() + 8));
      own::be32(out, static_cast<std::uint32_t>(info.size()));
      out.insert(out.end(), info.begin(), info.end());
      own::be32(out, 0); // global layer mask
    }
    own::be16(out, 1); // the merged image, run-length coded
    packedPlanes(out, height, width * static_cast<std::uint32_t>(bits / 8), kMergedColor, channels);
    return out;
  }
} // namespace luciole::test::magick
