#include "fs/gio_interop.h"
#include "i18n/i18n.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/preview_service.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <print>
#include <string>
#include <string_view>
#include <thread>

// The side pane's text through a real PreviewService, made by the text engine: encodings, refusals and colors.
namespace {
  using namespace std::string_literals;
  namespace fs = std::filesystem;

  void wait(auto predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!predicate()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  luciole::DirectoryEntry entry(const fs::path& path, std::string_view mime) {
    return {
        .id = 1,
        .place = luciole::Location::fromPath(path.native()),
        .name = path.filename().native(),
        .type = luciole::FileType::Regular,
        .size = std::nullopt,
        .modifiedSeconds = std::nullopt,
        .contentType = mime,
    };
  }

  struct Pane {
    luciole::test::TempFolder folder{"luciole-preview-engine"};
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview{thumbnails};

    const luciole::PreviewSnapshot& show(std::string_view name, std::string_view bytes, std::string_view mime) {
      const auto path = folder.path() / name;
      std::ofstream(path, std::ios::binary) << bytes;
      preview.show(entry(path, mime), 512);
      wait([&] { return !preview.busy(); });
      return preview.snapshot();
    }
  };

  void legacyAndWideEncodingsShowAsText() {
    Pane pane;
    // "café “quoted” € 5" in Windows-1252, twice over.
    const auto& latin =
        pane.show("notes.txt", "caf\xE9 \x93quoted\x94 \x80 5\ncaf\xE9 \x93quoted\x94 \x80 5\n", "text/plain");
    TEST_CHECK(latin.status == luciole::PreviewStatus::Ready);
    TEST_CHECK(latin.text == "café “quoted” € 5\ncafé “quoted” € 5\n");
    const auto& wide = pane.show(
        "wide.txt",
        "\xFF\xFE"
        "h\0i\0\n\0"s,
        "text/plain"
    );
    TEST_CHECK(wide.status == luciole::PreviewStatus::Ready && wide.text == "hi\n");
  }

  void refusalsSayWhy() {
    Pane pane;
    const auto& key = pane.show(
        "id_test", "-----BEGIN OPENSSH PRIVATE KEY-----\nAAAA\n-----END OPENSSH PRIVATE KEY-----\n", "text/plain"
    );
    TEST_CHECK(key.status == luciole::PreviewStatus::Unavailable && key.text.empty());
    TEST_CHECK(key.message == "This file holds a private key, so it is not shown.");
    const auto& nul = pane.show("nul.txt", "text\0binary\x01\x02\xFF end"s, "text/plain");
    TEST_CHECK(nul.status == luciole::PreviewStatus::Unavailable && nul.text.empty());
    TEST_CHECK(nul.message == "This file is not text in any encoding the preview reads.");
    const auto& blob = pane.show("blob", "text\0binary\x01\x02\xFF end"s, "application/octet-stream");
    TEST_CHECK(blob.status == luciole::PreviewStatus::Unavailable && blob.text.empty() && blob.message.empty());
  }

  // A key anywhere in the bytes the Workbench reads is refused in the pane too.
  void keyPastTheOldWindowIsRefused() {
    Pane pane;
    std::string text;
    while (text.size() < 100U * 1024U) {
      text += "an ordinary line of text before the key\n";
    }
    text += "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n";
    const auto& refused = pane.show("late.txt", text, "text/plain");
    TEST_CHECK(refused.status == luciole::PreviewStatus::Unavailable && refused.text.empty());
  }

  void knownLanguagesAreColoredWithoutTheExternalHighlighter() {
    const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    TEST_CHECK(setenv("PATH", "/nonexistent", 1) == 0);
    {
      Pane pane;
      const std::string source = "int main() {\n    return 42; // note\n}";
      const auto& colored = pane.show("a.cpp", source, "text/x-c++src");
      TEST_CHECK(colored.status == luciole::PreviewStatus::Ready && colored.text == source);
      TEST_CHECK(colored.highlights && colored.highlights->size() > 1);
      const auto& first = colored.highlights->front();
      TEST_CHECK(source.substr(first.begin, first.end - first.begin) == "int");
      const auto& plain = pane.show("sample.txt", source, "text/plain");
      TEST_CHECK(plain.text == source && !plain.highlights);
    }
    TEST_CHECK(setenv("PATH", path.c_str(), 1) == 0);
  }

  bool batIsInstalled() {
    const luciole::GString bat(g_find_program_in_path("bat"));
    return bat != nullptr;
  }

  const std::string kElixir = "defmodule A do\n  @x \"hello\"\nend\n";

  // The text shows at once and the colors of the external highlighter follow, never before the text.
  void unknownLanguageIsColoredAfterItShows() {
    Pane pane;
    std::size_t shownWithoutColors = 0;
    pane.preview.setChangedCallback([&] {
      const auto& view = pane.preview.snapshot();
      if (view.status == luciole::PreviewStatus::Ready && view.text == kElixir && !view.highlights) {
        TEST_CHECK(pane.preview.busy()); // the colors are still to come
        ++shownWithoutColors;
      }
    });
    const auto path = pane.folder.path() / "a.ex";
    std::ofstream(path, std::ios::binary) << kElixir;
    pane.preview.show(entry(path, "text/plain"), 512);
    wait([&] { return !pane.preview.busy(); });
    const auto& view = pane.preview.snapshot();
    TEST_CHECK(shownWithoutColors == 1);
    TEST_CHECK(view.status == luciole::PreviewStatus::Ready && view.text == kElixir && view.message.empty());
    TEST_CHECK(view.highlights != nullptr);
    TEST_CHECK(std::ranges::any_of(*view.highlights, [&](const luciole::PreviewHighlightSpan& span) {
      return kElixir.substr(span.begin, span.end - span.begin) == "defmodule";
    }));
  }

  // A selection that moves on while the highlighter runs never gets the old file's colors.
  void colorsOfASupersededFileAreDropped() {
    Pane pane;
    const auto path = pane.folder.path() / "a.ex";
    std::ofstream(path, std::ios::binary) << kElixir;
    pane.preview.show(entry(path, "text/plain"), 512);
    wait([&] {
      const auto& view = pane.preview.snapshot();
      return view.status == luciole::PreviewStatus::Ready && view.text == kElixir;
    });
    const auto& other = pane.show("b.txt", "second file\n", "text/plain");
    TEST_CHECK(other.text == "second file\n" && !other.highlights);
    wait([&] { return !pane.preview.busy(); });
    TEST_CHECK(pane.preview.snapshot().text == "second file\n" && !pane.preview.snapshot().highlights);
  }

  void missingHighlighterLeavesThePlainText() {
    const std::string path = std::getenv("PATH") ? std::getenv("PATH") : "";
    TEST_CHECK(setenv("PATH", "/nonexistent", 1) == 0);
    {
      Pane pane;
      const auto& view = pane.show("a.ex", kElixir, "text/plain");
      TEST_CHECK(view.status == luciole::PreviewStatus::Ready && view.text == kElixir);
      TEST_CHECK(!view.highlights && view.message.empty());
    }
    TEST_CHECK(setenv("PATH", path.c_str(), 1) == 0);
  }

  void emptyAndCutFilesNameThemselves() {
    Pane pane;
    TEST_CHECK(pane.show("empty.txt", "", "text/plain").message == i18n::tr("preview.status.empty"));
    std::string many;
    for (int i = 0; i < 300; ++i) {
      many += "line\n";
    }
    const auto& cut = pane.show("many.txt", many, "text/plain");
    TEST_CHECK(cut.status == luciole::PreviewStatus::Ready && cut.message == i18n::tr("preview.status.truncated"));
  }

  // A gray picture in the PAM format, which the application reads itself; its pixels are letters, so the file reads
  // as text as well.
  const std::string kPam = "P7\nWIDTH 3\nHEIGHT 2\nDEPTH 1\nMAXVAL 255\nTUPLTYPE GRAYSCALE\nENDHDR\nabcdef";

  // A picture the system could not type, by a name only the application's own readers know, goes to the thumbnail
  // path and not to the text reader, whose text would show its header.
  void anUntypedPictureIsNotShownAsText() {
    Pane pane;
    for (const std::string_view type : {"application/octet-stream", ""}) {
      const auto& view = pane.show("scan.pam", kPam, type);
      TEST_CHECK(view.text.empty() && view.message.empty());
    }
    // The same bytes typed as text, or named as text, are text.
    TEST_CHECK(pane.show("scan.pam", kPam, "text/plain").text == kPam);
    TEST_CHECK(pane.show("scan.txt", kPam, "application/octet-stream").text == kPam);
  }
} // namespace

int main() {
  anUntypedPictureIsNotShownAsText();
  legacyAndWideEncodingsShowAsText();
  refusalsSayWhy();
  keyPastTheOldWindowIsRefused();
  knownLanguagesAreColoredWithoutTheExternalHighlighter();
  emptyAndCutFilesNameThemselves();
  missingHighlighterLeavesThePlainText();
  if (batIsInstalled()) {
    unknownLanguageIsColoredAfterItShows();
    colorsOfASupersededFileAreDropped();
  } else {
    std::println("preview-engine: bat is not installed here, its rows are not checked");
  }
  std::println("preview-engine: all checks passed");
  return 0;
}
