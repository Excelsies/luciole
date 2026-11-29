#include "fs/location.h"
#include "test_check.h"
#include "ui/workbench/column_preview_content.h"
#include "ui/workbench/column_preview_notice.h"

#include <array>
#include <print>
#include <string_view>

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
      Row{"voice.g722", "text/plain", Kind::Text, Kind::Text}, // not verified to play: left to the system's type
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
      Row{"paint.kra", "application/x-krita", Kind::Notice, Kind::Notice},
      Row{"sky.fits", "application/fits", Kind::Notice, Kind::Notice},
      Row{"image.miff", "text/plain", Kind::Notice, Kind::Notice},
      Row{"image.pam", "text/plain", Kind::Notice, Kind::Notice},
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

  void notices() {
    const auto fbx = luciole::unsupportedFormatNotice("Scene.FBX");
    TEST_CHECK(
        fbx && fbx->sentence == "This is an FBX model, which this build cannot show." && fbx->badge == "Unsupported"
    );
    const auto usd = luciole::unsupportedFormatNotice("a.usdz");
    TEST_CHECK(usd && usd->sentence == "This is a USD scene, which this build cannot show.");
    const auto kra = luciole::unsupportedFormatNotice("a.kra");
    TEST_CHECK(kra && kra->sentence == "This is a Krita picture, which this build cannot show.");
    // A format with a reader, a plain name and a name without an extension say nothing.
    TEST_CHECK(!luciole::unsupportedFormatNotice("a.stl"));
    TEST_CHECK(!luciole::unsupportedFormatNotice("notes.txt"));
    TEST_CHECK(!luciole::unsupportedFormatNotice(".fbx"));
    TEST_CHECK(!luciole::unsupportedFormatNotice("fbx"));
    TEST_CHECK(luciole::unsupportedPictureNotice().sentence == "This picture format is not supported.");
    TEST_CHECK(luciole::unsupportedPictureNotice().badge == "Unsupported");
    TEST_CHECK(luciole::unreadablePictureNotice().sentence == "This picture could not be read.");
    TEST_CHECK(luciole::unreadablePictureNotice().badge == "Read error");
    TEST_CHECK(luciole::largePictureNotice().sentence == "This picture is too large to preview.");
    TEST_CHECK(luciole::largePictureNotice().badge == "Too large");
  }
} // namespace

int main() {
  everyRow();
  notices();
  std::println("column-preview-kind-names: {} rows checked", kRows.size());
  return 0;
}
