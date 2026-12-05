#include "imaging/own_picture.h"

#include "fs/gio_ptr.h"
#include "imaging/picture_readers.h"
#include "imaging/raster_decoder.h"

#include <algorithm>
#include <array>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <new>
#include <stdexcept>

namespace luciole {
  namespace {
    struct Reader {
      std::string_view type;
      PictureResult (*read)(PictureBytes, std::uint64_t);
    };

    constexpr std::array kReaders{
        Reader{"image/x-farbfeld", readFarbfeld},
        Reader{"image/farbfeld", readFarbfeld},
        Reader{"image/x-portable-arbitrarymap", readPam},
        Reader{"image/x-pfm", readPfm},
        Reader{"image/vnd.zbrush.pcx", readPcx},
        Reader{"image/x-pcx", readPcx},
        Reader{"image/x-sgi", readSgi},
        Reader{"image/sgi", readSgi},
        Reader{"image/x-rgb", readSgi},
        Reader{"image/x-cmu-raster", readSunRaster},
        Reader{"image/x-sun-raster", readSunRaster},
        Reader{"image/vnd.wap.wbmp", readWbmp},
        Reader{"image/x-xbitmap", readXbm},
        Reader{"image/x-xbm", readXbm},
        Reader{"image/x-xwindowdump", readXwd},
        Reader{"image/fits", readFits},
        Reader{"image/dpx", readDpx},
    };

    // The picture at its own size is wrapped, not copied, for the resizer the other loaders' pictures go through.
    std::expected<LoadedImageFile, std::string> fit(DecodedRasterImage& picture, int target, std::uint64_t maxPixels) {
      const GioPtr<GdkPixbuf> pixbuf(gdk_pixbuf_new_from_data(
          picture.pixels.data(), GDK_COLORSPACE_RGB, TRUE, 8, picture.width, picture.height, picture.width * 4, nullptr,
          nullptr
      ));
      if (!pixbuf) {
        return std::unexpected("cannot hold the decoded picture");
      }
      auto image = fitRasterPixels(pixbuf.get(), target, maxPixels);
      if (image) {
        image->sourceWidth = picture.width;
        image->sourceHeight = picture.height;
      }
      return image;
    }
  } // namespace

  std::optional<std::expected<LoadedImageFile, std::string>>
  decodeOwnPicture(std::span<const std::uint8_t> bytes, std::string_view mime, int target, std::uint64_t maxPixels) {
    const auto* reader = std::ranges::find(kReaders, mime, &Reader::type);
    if (reader == kReaders.end()) {
      return std::nullopt;
    }
    try {
      auto picture = reader->read(bytes, maxPixels);
      if (!picture) {
        return std::unexpected(picture.error());
      }
      return fit(*picture, target, maxPixels);
    } catch (const PictureTruncated&) {
      return std::unexpected(pictureDamaged(mime, "the picture ends early"));
    } catch (const std::bad_alloc&) {
      return std::unexpected(imageFailureMessage(ImageFailure::TooLarge, "not enough memory for the picture"));
    } catch (const std::length_error&) {
      return std::unexpected(imageFailureMessage(ImageFailure::TooLarge, "the picture is larger than memory holds"));
    }
  }
} // namespace luciole
