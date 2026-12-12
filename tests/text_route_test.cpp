#include "test_check.h"
#include "thumbnails/text_route.h"

#include <array>
#include <print>
#include <string_view>

// Which route a file takes to the text engine, by its name and the type the system gave it.
namespace {
  using luciole::TextRoute;

  struct Row {
    std::string_view name;
    std::string_view type;
    TextRoute route;
  };

  constexpr std::array kRows{
      // Text: the type, a listed text type, or the name says so.
      Row{"a.txt", "text/plain", TextRoute::Text},
      Row{"a", "text/x-csrc", TextRoute::Text},
      Row{"run.sh", "application/x-shellscript", TextRoute::Text},
      Row{"data.json", "application/vnd.api+json", TextRoute::Text},
      Row{"a.rs", "", TextRoute::Text},
      Row{"a.rs", "application/octet-stream", TextRoute::Text},
      Row{"x.zzz", "application/x-perl", TextRoute::Text}, // the system calls it a kind of plain text
      Row{"key.pem", "application/x-pem-file", TextRoute::Text},
      // Playlists are typed as audio and hold text.
      Row{"a.m3u", "audio/x-mpegurl", TextRoute::Text},
      Row{"a.pls", "audio/x-scpls", TextRoute::Text},
      Row{"a.m3u8", "application/vnd.apple.mpegurl", TextRoute::Text},
      // Unknown: the system named no type, and the name does not say.
      Row{"notes", "application/octet-stream", TextRoute::Unknown},
      Row{"notes", "", TextRoute::Unknown},
      Row{"empty", "application/x-zerosize", TextRoute::Unknown},
      Row{"clip.mp4", "application/x-zerosize", TextRoute::Unknown},
      // Other: pictures, sound, video, documents and known binaries, whatever the name says.
      Row{"a.ts", "video/mp2t", TextRoute::Other},
      Row{"a.png", "image/png", TextRoute::Other},
      Row{"a.txt", "image/png", TextRoute::Other},
      Row{"a.mp3", "audio/mpeg", TextRoute::Other},
      Row{"a.pdf", "application/pdf", TextRoute::Other},
      Row{"clip.h264", "", TextRoute::Other},
      Row{"clip.h264", "application/octet-stream", TextRoute::Other},
      Row{"a.out", "application/x-executable", TextRoute::Other},
      Row{"Inter.woff", "font/woff", TextRoute::Other},
      Row{"slides.odp", "application/vnd.oasis.opendocument.presentation", TextRoute::Other},
      Row{"x.bin", "application/x-foo-bar", TextRoute::Other},
      Row{"a.zip", "application/zip", TextRoute::Other},
  };

  struct ReadRow {
    std::string_view name;
    std::string_view type;
    bool reads;
  };

  // What the preview reads through the text engine: the text route, and the unknown route unless the application reads
  // the file as a picture itself.
  constexpr std::array kReadRows{
      ReadRow{"a.txt", "text/plain", true},
      ReadRow{"a.m3u", "audio/x-mpegurl", true},
      ReadRow{"notes", "application/octet-stream", true},
      ReadRow{"notes", "", true},
      ReadRow{"empty", "application/x-zerosize", true},
      ReadRow{"scan.pam", "application/octet-stream", false},
      ReadRow{"scan.pam", "", false},
      ReadRow{"scan.pam", "text/plain", true},
      ReadRow{"a.png", "image/png", false},
      ReadRow{"doc.rtf", "application/rtf", false},
      ReadRow{"a.pdf", "application/pdf", false},
      ReadRow{"a.zip", "application/zip", false},
  };

  void readsAsTextRows() {
    for (const auto& row : kReadRows) {
      if (luciole::readsAsText(row.name, row.type) != row.reads) {
        std::println("{} ({}): reads as text {}", row.name, row.type, !row.reads);
      }
      TEST_CHECK(luciole::readsAsText(row.name, row.type) == row.reads);
    }
  }

  void everyRow() {
    for (const auto& row : kRows) {
      const auto route = luciole::textRoute(row.name, row.type);
      if (route != row.route) {
        std::println("{} ({}): route {}", row.name, row.type, static_cast<int>(route));
      }
      TEST_CHECK(route == row.route);
    }
  }

  void knownBinaries() {
    TEST_CHECK(luciole::knownBinaryContentType("application/x-executable"));
    TEST_CHECK(luciole::knownBinaryContentType("font/woff"));
    TEST_CHECK(luciole::knownBinaryContentType("application/x-font-otf"));
    TEST_CHECK(luciole::knownBinaryContentType("application/vnd.oasis.opendocument.text"));
    TEST_CHECK(luciole::knownBinaryContentType("inode/directory"));
    TEST_CHECK(!luciole::knownBinaryContentType("text/plain"));
    TEST_CHECK(!luciole::knownBinaryContentType("application/x-godot-scene"));
    TEST_CHECK(!luciole::knownBinaryContentType(""));
  }
} // namespace

int main() {
  everyRow();
  readsAsTextRows();
  knownBinaries();
  std::println("text-route: {} rows checked", kRows.size());
  return 0;
}
