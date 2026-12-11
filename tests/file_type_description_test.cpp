#include "fs/file_metadata.h"
#include "fs/gio_ptr.h"
#include "fs/picture_kind_name.h"
#include "test_check.h"

#include <gio/gio.h>
#include <print>
#include <string>
#include <string_view>

// What the kind of a file is called: the system's own description, and for a picture format the application reads
// where the system has none (it would give "image/x-miff type"), the application's name in words.
namespace {
  struct Row {
    std::string_view type, name;
  };

  constexpr Row kOwnTypes[]{
      {"image/x-farbfeld", "Farbfeld picture"},
      {"image/farbfeld", "Farbfeld picture"},
      {"image/x-portable-arbitrarymap", "PAM picture"},
      {"image/x-pfm", "PFM picture"},
      {"image/vnd.zbrush.pcx", "PCX picture"},
      {"image/x-pcx", "PCX picture"},
      {"image/x-sgi", "SGI picture"},
      {"image/sgi", "SGI picture"},
      {"image/x-rgb", "SGI picture"},
      {"image/x-cmu-raster", "Sun raster picture"},
      {"image/x-sun-raster", "Sun raster picture"},
      {"image/vnd.wap.wbmp", "WBMP picture"},
      {"image/x-xbitmap", "XBM picture"},
      {"image/x-xbm", "XBM picture"},
      {"image/x-xwindowdump", "XWD picture"},
      {"image/fits", "FITS picture"},
      {"image/dpx", "DPX picture"},
      {"image/x-krita", "Krita picture"},
      {"image/openraster", "OpenRaster picture"},
      {"image/x-miff", "MIFF picture"},
      {"image/vnd.adobe.photoshop", "Photoshop picture"},
      {"image/x-psd", "Photoshop picture"},
      {"image/x-jng", "JNG picture"},
      {"image/x-photo-cd", "Photo CD picture"},
      {"image/x-pict", "Macintosh PICT picture"},
  };

  std::string systemDescription(std::string_view type) {
    const luciole::GString description(g_content_type_get_description(std::string(type).c_str()));
    return description ? description.get() : "";
  }

  void everyOwnFormatHasAName() {
    for (const auto& row : kOwnTypes) {
      const auto kind = luciole::pictureKindName(row.type);
      TEST_CHECK(kind && *kind == row.name);
    }
    TEST_CHECK(!luciole::pictureKindName("image/png"));
    TEST_CHECK(!luciole::pictureKindName("text/plain"));
    TEST_CHECK(!luciole::pictureKindName(""));
  }

  // The system's description stays where it has one; where it only says the type, the name in words replaces it.
  void theDescriptionNamesTheKind() {
    for (const auto& row : kOwnTypes) {
      const auto shown =
          luciole::fileTypeDescription(luciole::FileType::Regular, false, luciole::InternedText(std::string(row.type)));
      const auto system = systemDescription(row.type);
      const bool generic = system.empty() || system.contains(row.type);
      std::println("{} -> {}{}", row.type, shown, generic ? " (the system has none)" : " (the system's)");
      TEST_CHECK(shown == (generic ? std::string(row.name) : system));
    }
    // A type that is no picture of the application's keeps what the system says, generic or not.
    const std::string other = "application/x-luciole-nothing-known";
    TEST_CHECK(
        luciole::fileTypeDescription(luciole::FileType::Regular, false, luciole::InternedText(other))
        == systemDescription(other)
    );
  }
} // namespace

int main() {
  everyOwnFormatHasAName();
  theDescriptionNamesTheKind();
  std::println("file-type-description: all checks passed");
  return 0;
}
