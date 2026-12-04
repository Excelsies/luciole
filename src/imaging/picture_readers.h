#pragma once

#include "imaging/picture_reading.h"

// The readers of the application's own picture formats. Each takes the file's bytes and the most pixels it may decode,
// and returns straight RGBA at the picture's own size, or why not: a damaged picture, one in a variant the reader does
// not read, or one with more pixels than the budget. Selected by type in own_picture.h.
namespace luciole {
  PictureResult readFarbfeld(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readPam(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readPfm(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readPcx(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readSgi(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readSunRaster(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readWbmp(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readXbm(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readXwd(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readFits(PictureBytes bytes, std::uint64_t maxPixels);
  PictureResult readDpx(PictureBytes bytes, std::uint64_t maxPixels);
} // namespace luciole
