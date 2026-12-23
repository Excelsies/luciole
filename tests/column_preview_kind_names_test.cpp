#include "fs/archive_container_types.h"
#include "fs/location.h"
#include "test_check.h"
#include "thumbnails/magick_picture.h"
#include "ui/workbench/column_preview_content.h"
#include "ui/workbench/column_preview_notice.h"

#include <array>
#include <cstdlib>
#include <print>
#include <string>
#include <string_view>
#include <utility>

// Files the system types by another name than their content: playlists typed as audio, text with no known name,
// media the system does not call video or audio, and formats this build knows only by name.
namespace {
  using luciole::ColumnPreviewKind;
  using luciole::Location;
  using Kind = ColumnPreviewKind;

  struct Row {
    std::string_view name;
    std::string_view type;
    Kind withPlayback;
    Kind withoutPlayback;
  };

  constexpr std::array kRows{
      // Playlists are text, whatever audio type the system gives them.
      Row{"list.m3u", "audio/x-mpegurl", Kind::Text, Kind::Text},
      Row{"list.m3u8", "audio/x-mpegurl", Kind::Text, Kind::Text},
      Row{"radio.pls", "audio/x-scpls", Kind::Text, Kind::Text},
      Row{"radio.asx", "audio/x-ms-asx", Kind::Text, Kind::Text},
      Row{"radio.xspf", "application/xspf+xml", Kind::Text, Kind::Text},
      Row{"album.cue", "application/x-cue", Kind::Text, Kind::Text},
      // A type nothing names: the bytes decide, and non-text falls back to the page's own preview.
      Row{"level.tscn", "application/x-godot-scene", Kind::Sniffed, Kind::Sniffed},
      Row{"level.tres", "application/x-godot-resource", Kind::Sniffed, Kind::Sniffed},
      Row{"notes.bak", "application/x-trash", Kind::Sniffed, Kind::Sniffed},
      Row{"macro.as", "application/x-applix-spreadsheet", Kind::Sniffed, Kind::Sniffed},
      Row{"cube.txtstl", "model/stl", Kind::Sniffed, Kind::Sniffed},
      Row{"data.xyz", "chemical/x-xyz", Kind::Sniffed, Kind::Sniffed},
      // Known binary kinds stay with the page's own preview.
      Row{"a.out", "application/x-executable", Kind::Still, Kind::Still},
      Row{"lib.so", "application/x-sharedlib", Kind::Still, Kind::Still},
      Row{"letter.rtf", "application/rtf", Kind::Still, Kind::Still},
      Row{"slides.odp", "application/vnd.oasis.opendocument.presentation", Kind::Still, Kind::Still},
      Row{"Inter.otf", "application/x-font-otf", Kind::Still, Kind::Still},
      Row{"Inter.woff", "font/woff", Kind::Still, Kind::Still},
      // An empty file of a media or picture name is empty, not a player or a decoder's failure.
      Row{"clip.mp4", "application/x-zerosize", Kind::Binary, Kind::Binary},
      Row{"tone.mp3", "application/x-zerosize", Kind::Binary, Kind::Binary},
      Row{"photo.png", "application/x-zerosize", Kind::Binary, Kind::Binary},
      // Media the system does not call video or audio goes to the player by its name.
      Row{"cut.mxf", "application/mxf", Kind::Media, Kind::Still},
      Row{"show.asf", "application/vnd.ms-asf", Kind::Media, Kind::Still},
      Row{"old.rm", "application/vnd.rn-realmedia", Kind::Media, Kind::Still},
      Row{"clip.ivf", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"clip.nut", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"raw.h264", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"raw.hevc", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"raw.h265", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"sound.caf", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"sound.w64", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"sound.sbc", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"sound.sf", "application/octet-stream", Kind::Media, Kind::Still},
      // Formats known by name only: a sentence, until a reader is added.
      Row{"scene.fbx", "text/plain", Kind::Notice, Kind::Notice},
      Row{"scene.dae", "model/vnd.collada+xml", Kind::Notice, Kind::Notice},
      Row{"part.3mf", "model/3mf", Kind::Notice, Kind::Notice},
      Row{"scene.usda", "text/plain", Kind::Notice, Kind::Notice},
      Row{"scene.usdz", "model/vnd.usdz+zip", Kind::Notice, Kind::Notice},
      Row{"scene.wrl", "model/vrml", Kind::Notice, Kind::Notice},
      Row{"cube.off", "text/plain", Kind::Notice, Kind::Notice},
      Row{"part.step", "model/step", Kind::Notice, Kind::Notice},
      Row{"scene.blend", "application/x-blender", Kind::Notice, Kind::Notice},
      // Blender saves compressed, which the system may call an archive: the bytes decide, and else it is listed.
      Row{"scene.blend", "application/gzip", Kind::Notice, Kind::Notice},
      Row{"scene.blend", "application/zstd", Kind::Notice, Kind::Notice},
      // Pictures only ImageMagick reads are a notice while it is missing; the type says what the file is, or the bytes.
      Row{"image.miff", "text/plain", Kind::Notice, Kind::Notice},
      Row{"layers.psd", "image/vnd.adobe.photoshop", Kind::Notice, Kind::Notice},
      Row{"anim.jng", "image/x-jng", Kind::Notice, Kind::Notice},
      Row{"photo.pcd", "image/x-photo-cd", Kind::Notice, Kind::Notice},
      Row{"scene.pict", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"scene.pict", "image/x-pict", Kind::Picture, Kind::Picture},
      // Formats the application reads itself, whatever the system calls them.
      Row{"paint.kra", "application/x-krita", Kind::Picture, Kind::Picture},
      Row{"sky.fits", "application/fits", Kind::Picture, Kind::Picture},
      Row{"image.pam", "text/plain", Kind::Text, Kind::Text},
      Row{"image.pam", "", Kind::Picture, Kind::Picture},
      Row{"words.pam", "image/png", Kind::Animation, Kind::Animation},
      // The name decides only where the type does not say something else.
      Row{"notes.rm", "text/plain", Kind::Text, Kind::Text},
      Row{"a.sf", "text/plain", Kind::Text, Kind::Text},
      Row{"todo.caf", "text/plain", Kind::Text, Kind::Text},
      Row{"clip.mp4", "application/pdf", Kind::Pdf, Kind::Pdf},
      Row{"x.asf", "application/zip", Kind::Archive, Kind::Archive},
      Row{"clip.mxf", "application/mxf", Kind::Media, Kind::Still},
      Row{"clip.rm", "application/vnd.rn-realmedia", Kind::Media, Kind::Still},
      Row{"clip.asf", "application/vnd.ms-asf", Kind::Media, Kind::Still},
      Row{"clip.h264", "", Kind::Media, Kind::Still},
      Row{"clip.h264", "application/octet-stream", Kind::Media, Kind::Still},
      Row{"pic.sf", "image/png", Kind::Animation, Kind::Animation},
      // Sound files nobody here plays: a notice where the bytes or an unknown type say what they are.
      Row{"a.thd", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"a.mlp", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"a.adx", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"a.swf", "application/vnd.adobe.flash.movie", Kind::Notice, Kind::Notice},
      Row{"a.dfpwm", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"a.dfpwm", "text/plain", Kind::Text, Kind::Text}, // no signature: the system's type stands
      Row{"a.g722", "text/plain", Kind::Text, Kind::Text},
      Row{"a.g722", "application/octet-stream", Kind::Notice, Kind::Notice},
      Row{"a.obu", "image/x-tga", Kind::Picture, Kind::Picture},
      Row{"a.obu", "application/octet-stream", Kind::Notice, Kind::Notice},
      // PostScript is a notice, and an Illustrator file is checked for the PDF it may be.
      Row{"a.ps", "application/postscript", Kind::Notice, Kind::Notice},
      Row{"a.eps", "image/x-eps", Kind::Notice, Kind::Notice},
      Row{"a.ai", "application/illustrator", Kind::Notice, Kind::Notice},
      // Formats with a reader stay as they were.
      Row{"cube.stl", "model/stl", Kind::Mesh, Kind::Mesh},
      Row{"cube.glb", "model/gltf-binary", Kind::Mesh, Kind::Mesh},
  };

  Location file(std::string_view name) { return Location::fromPath("/srv/files/" + std::string(name)); }

  void everyRow() {
    for (const auto& row : kRows) {
      const auto with = luciole::columnPreviewKind(file(row.name), row.type, true, true, {});
      const auto without = luciole::columnPreviewKind(file(row.name), row.type, true, false, {});
      if (with != row.withPlayback || without != row.withoutPlayback) {
        std::println("{} ({}): {} and {}", row.name, row.type, static_cast<int>(with), static_cast<int>(without));
      }
      TEST_CHECK(with == row.withPlayback);
      TEST_CHECK(without == row.withoutPlayback);
    }
  }

  // A container the Archive-Like Files setting switches on lists its entries; with it off the notice may apply.
  void archiveSwitch() {
    luciole::ArchiveContainerSet on;
    on.set();
    for (const auto& [name, type] :
         {std::pair<std::string_view, std::string_view>{"part.3mf", "model/3mf"},
          {"scene.usdz", "model/vnd.usdz+zip"}}) {
      TEST_CHECK(luciole::columnPreviewKind(file(name), type, true, true, on) == Kind::Archive);
      TEST_CHECK(luciole::columnPreviewKind(file(name), type, true, true, {}) == Kind::Notice);
    }
    // A Krita file is a picture with the switch off.
    TEST_CHECK(luciole::columnPreviewKind(file("paint.kra"), "application/x-krita", true, true, on) == Kind::Archive);
    TEST_CHECK(luciole::columnPreviewKind(file("paint.kra"), "application/x-krita", true, true, {}) == Kind::Picture);
  }

  void notices() {
    const auto fbx = luciole::unsupportedFormatNotice("Scene.FBX");
    TEST_CHECK(
        fbx && fbx->sentence == "This is an FBX model, which this build cannot show." && fbx->badge == "Unsupported"
    );
    const auto usd = luciole::unsupportedFormatNotice("a.usdz");
    TEST_CHECK(usd && usd->sentence == "This is a USD scene, which this build cannot show.");
    const auto miff = luciole::unsupportedFormatNotice("a.miff");
    TEST_CHECK(
        miff
        && miff->sentence
            == "This is an ImageMagick picture, which needs ImageMagick and a working Bubblewrap installed to show."
    );
    const auto psd = luciole::unsupportedFormatNotice("a.psd");
    TEST_CHECK(
        psd
        && psd->sentence
            == "This is a Photoshop picture, which needs ImageMagick and a working Bubblewrap installed to show."
        && psd->badge == "Unsupported"
    );
    // Formats with a reader of their own say nothing.
    for (const char* name : {"a.kra", "a.fits", "a.fts", "a.pam"}) {
      TEST_CHECK(!luciole::unsupportedFormatNotice(name));
    }
    // A format with a reader, a plain name and a name without an extension say nothing.
    TEST_CHECK(!luciole::unsupportedFormatNotice("a.stl"));
    TEST_CHECK(!luciole::unsupportedFormatNotice("notes.txt"));
    TEST_CHECK(!luciole::unsupportedFormatNotice(".fbx"));
    TEST_CHECK(!luciole::unsupportedFormatNotice("fbx"));
    // The bytes confirm a name: ordinary text under the same name is not the format.
    struct Case {
      std::string_view name;
      std::string_view head;
      bool real;
    };
    const std::string photoCd = std::string(2048, '\xFF') + "PCD_IPI",
                      notPhotoCd = std::string(2048, '\xFF') + "PCD_XXX";
    for (const auto& [name, head, real] : {
             Case{"a.off", "OFF\n8 6 0\n", true},
             Case{"a.off", "backup of my notes\n", false},
             Case{"tune.abc", "X:1\nT:Tune\nK:C\nabc|\n", false},
             Case{"a.abc", "Ogawa\0\0\0", true},
             Case{"a.fbx", "Kaydara FBX Binary  ", true},
             Case{"a.fbx", "; FBX 7.3.0 project file\n", true},
             Case{"a.fbx", "plain words", false},
             Case{"a.wrl", "#VRML V2.0 utf8\n", true},
             Case{"a.wrl", "words", false},
             Case{"a.x3d", "<?xml version=\"1.0\"?>\n<X3D version=\"3.3\">", true},
             Case{"a.x3d", "<html>", false},
             Case{"a.dae", "<?xml version=\"1.0\"?><COLLADA xmlns=\"x\">", true},
             Case{"a.amf", "<?xml version=\"1.0\"?>\n<amf unit=\"mm\">", true},
             Case{"a.amf", "amf is words", false},
             Case{"a.usda", "#usda 1.0\n", true},
             Case{"a.usdc", "PXR-USDC", true},
             Case{"a.usdz", "PK\x03\x04", true},
             Case{"a.3mf", "PK\x03\x04", true},
             Case{"a.3mf", "text", false},
             Case{"a.step", "ISO-10303-21;\nHEADER;", true},
             Case{"a.dxf", "  0\nSECTION\n  2\nHEADER\n", true},
             Case{"a.dxf", "an ordinary file\n", false},
             Case{"a.blend", "BLENDER-v300", true},
             Case{"a.3ds", std::string_view("\x4D\x4D\x10\x00\x00\x00", 6), true},
             Case{"a.lwo", std::string_view("FORM\0\0\0\x10LWO2", 12), true},
             Case{"a.kra", "PK\x03\x04", false},
             Case{"a.fits", "SIMPLE  =                    T", false},
             Case{"a.miff", "id=ImageMagick  version=1", true},
             Case{"a.psd", "8BPS\0\1", true},
             Case{"a.psd", "words", false},
             Case{"a.jng", "\x8bJNG\r\n\x1a\n", true},
             Case{"a.jng", "words", false},
             Case{"a.pcd", photoCd, true},
             Case{"a.pcd", notPhotoCd, false},
             Case{"a.pcd", "PCD_IPI", false},
             Case{"a.miff", "words", false},
             Case{"a.pam", "P7\nWIDTH 2\n", false},
             Case{"a.mng", "\x8aMNG\r\n\x1a\n", true},
             Case{"a.thd", std::string_view("\0\0\0\0\xF8\x72\x6F\xBA", 8), true},
             Case{"a.swf", "FWS\x09", true},
             Case{"a.iges", std::string(72, ' ') + "S      1", true},
         }) {
      TEST_CHECK(luciole::confirmedFormatNotice(name, head, "text/plain").has_value() == real);
    }
    const auto thd = luciole::confirmedFormatNotice("a.thd", std::string_view("\0\0\0\0\xF8\x72\x6F\xBA", 8), "");
    TEST_CHECK(thd && thd->sentence == "This is a Dolby TrueHD sound file, which this build cannot play.");
    TEST_CHECK(luciole::confirmedFormatNotice("a.ps", "%!PS-Adobe-3.0\n", "application/postscript"));
    TEST_CHECK(luciole::confirmedFormatNotice("a.eps", "%!PS-Adobe-3.0 EPSF-3.0\n", "image/x-eps"));
    TEST_CHECK(!luciole::confirmedFormatNotice("a.ps", "just words", "application/postscript"));
    TEST_CHECK(luciole::confirmedFormatNotice("a.ai", "%!PS-Adobe-3.0\n", "application/illustrator"));
    TEST_CHECK(!luciole::confirmedFormatNotice("a.ai", "%PDF-1.5\n", "application/illustrator"));
    TEST_CHECK(
        luciole::confirmedFormatNotice("a.ps", "%!PS-Adobe-3.0\n", "application/postscript")->sentence
        == "This is a PostScript document, which this build cannot show."
    );
    // No signature to check: only a type the system does not know leaves the name to decide.
    TEST_CHECK(luciole::confirmedFormatNotice("a.dfpwm", "x", "application/octet-stream"));
    TEST_CHECK(!luciole::confirmedFormatNotice("a.dfpwm", "x", "text/plain"));
    TEST_CHECK(luciole::unsupportedPictureNotice().sentence == "This picture format is not supported.");
    TEST_CHECK(luciole::unsupportedPictureNotice().badge == "Unsupported");
    TEST_CHECK(
        luciole::unreadablePictureNotice().sentence
        == "This picture is damaged or uses a variant this build does not decode."
    );
    TEST_CHECK(luciole::unreadablePictureNotice().badge == "Read error");
    TEST_CHECK(luciole::largePictureNotice().sentence == "This picture is too large to preview.");
    TEST_CHECK(luciole::largePictureNotice().badge == "Too large");
    TEST_CHECK(
        luciole::refusedPictureNotice().sentence == "This picture's format is not allowed by the reader's safety rules."
    );
    TEST_CHECK(luciole::refusedPictureNotice().badge == "Refused");
  }

  // With ImageMagick and a sandbox that runs it, the same files are pictures and say nothing.
  void withImageMagick() {
    TEST_CHECK(luciole::magickAvailable());
    for (const auto& [name, type] :
         {std::pair<std::string_view, std::string_view>{"image.miff", "application/octet-stream"},
          {"layers.psd", "image/vnd.adobe.photoshop"},
          {"anim.jng", "image/x-jng"},
          {"photo.pcd", "image/x-photo-cd"},
          {"scene.pict", "image/x-pict"},
          {"scene.pict", "application/octet-stream"}}) {
      const auto kind = luciole::columnPreviewKind(file(name), type, true, true, {});
      // A type no picture is named by stays what it was; the name alone makes a picture of MIFF only.
      TEST_CHECK(kind == Kind::Picture || (name == "scene.pict" && type == "application/octet-stream"));
      TEST_CHECK(!luciole::unsupportedFormatNotice(name));
    }
    TEST_CHECK(luciole::unsupportedFormatNotice("a.ps"));
    // Plain text under the name of MIFF stays text; the bytes of a real MIFF make the look take it as a picture.
    TEST_CHECK(luciole::columnPreviewKind(file("image.miff"), "text/plain", true, true, {}) == Kind::Text);
  }
} // namespace

int main() {
  const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
  // The rows above are those of a system with no ImageMagick.
  TEST_CHECK(setenv("PATH", "/nonexistent", 1) == 0);
  everyRow();
  archiveSwitch();
  notices();
  TEST_CHECK(setenv("PATH", path.c_str(), 1) == 0);
  if (luciole::magickAvailable()) {
    withImageMagick();
  } else {
    std::println("column-preview-kind-names: ImageMagick is not available here, its rows are not checked");
  }
  std::println("column-preview-kind-names: {} rows checked", kRows.size());
  return 0;
}
