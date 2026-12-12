#include "fake_bat.h"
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
#include <vector>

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
    luciole::PreviewService preview;

    explicit Pane(std::chrono::milliseconds highlighterDelay = luciole::kHighlighterDelay)
        : preview(thumbnails, highlighterDelay) {}

    // Shows the file and waits for its text only, not for the colors that follow.
    const luciole::PreviewSnapshot& showText(std::string_view name, std::string_view bytes, std::string_view mime) {
      const auto path = folder.path() / name;
      std::ofstream(path, std::ios::binary) << bytes;
      preview.show(entry(path, mime), 512);
      wait([&] { return preview.snapshot().status == luciole::PreviewStatus::Ready; });
      return preview.snapshot();
    }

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
    TEST_CHECK(key.status == luciole::PreviewStatus::Unavailable);
    TEST_CHECK(key.text == "This file holds a private key, so it is not shown." && key.message == "Private key");
    const auto& nul = pane.show("nul.txt", "text\0binary\x01\x02\xFF end"s, "text/plain");
    TEST_CHECK(nul.status == luciole::PreviewStatus::Unavailable && nul.text.empty());
    TEST_CHECK(nul.message == "Not UTF-8 text");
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
    TEST_CHECK(refused.status == luciole::PreviewStatus::Unavailable && refused.message == "Private key");
    TEST_CHECK(refused.text == "This file holds a private key, so it is not shown.");
  }

  void knownLanguagesAreColoredWithoutTheExternalHighlighter() {
    const luciole::test::PathScope noPrograms("/nonexistent");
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
    TEST_CHECK(shownWithoutColors >= 1); // the text showed before its colors, once or more
    TEST_CHECK(view.status == luciole::PreviewStatus::Ready && view.text == kElixir && view.message.empty());
    TEST_CHECK(view.highlights != nullptr);
    TEST_CHECK(std::ranges::any_of(*view.highlights, [&](const luciole::PreviewHighlightSpan& span) {
      return kElixir.substr(span.begin, span.end - span.begin) == "defmodule";
    }));
  }

  // The stand-in highlighter is a real process that has ended, and its worker has answered, before the main context
  // takes the answer: a selection that moves on in that gap never shows the old file's colors. The new selection
  // cancels the answer's task, which is what drops it; the serial check beside it cannot be reached, since every new
  // selection cancels first.
  void colorsOfASupersededFileAreDropped() {
    luciole::test::FakeBat bat;
    bat.hold();
    Pane pane;
    const auto path = pane.folder.path() / "a.ex";
    std::ofstream(path, std::ios::binary) << kElixir;
    pane.preview.show(entry(path, "text/plain"), 512);
    wait([&] { return bat.started(); });
    bat.release();
    // The process ends and its worker answers while nothing takes the answer from the main context.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((!bat.done() || g_main_context_pending(nullptr) == FALSE) && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(bat.done() && g_main_context_pending(nullptr) != FALSE);
    TEST_CHECK(pane.preview.busy()); // the answer is still to come
    std::size_t staleColors = 0;
    pane.preview.setChangedCallback([&] {
      const auto& view = pane.preview.snapshot();
      staleColors += view.highlights != nullptr && view.text != kElixir ? 1 : 0; // a's colors over another file
    });
    const auto& other = pane.show("b.txt", "second file\n", "text/plain");
    TEST_CHECK(other.text == "second file\n" && !other.highlights);
    TEST_CHECK(staleColors == 0);
    TEST_CHECK(bat.starts() == 1);
  }

  // The main context runs for `time`, as a selection rests on a file between two key repeats.
  void rest(std::chrono::milliseconds time) {
    const auto end = std::chrono::steady_clock::now() + time;
    while (std::chrono::steady_clock::now() < end) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // Moving through files starts no highlighter at all: it waits for the selection to rest on one.
  void quickSelectionsStartNoHighlighter() {
    luciole::test::FakeBat bat;
    Pane pane(std::chrono::seconds(60));
    for (int i = 0; i < 8; ++i) {
      const auto& view = pane.showText("f" + std::to_string(i) + ".ex", kElixir, "text/plain");
      TEST_CHECK(view.text == kElixir && !view.highlights);
      rest(std::chrono::milliseconds(30)); // a held arrow key moves on about every 30 ms
    }
    TEST_CHECK(bat.starts() == 0);
  }

  // A file that stays the selection starts the highlighter once, for that file, and nothing runs after its colors came.
  // The files passed through on the way start none: quickSelectionsStartNoHighlighter holds that, with a delay no
  // stall can outlast.
  void aSelectionThatStaysStartsOneHighlighter() {
    luciole::test::FakeBat bat;
    Pane pane;
    const auto& view = pane.show("stay.ex", kElixir, "text/plain");
    TEST_CHECK(view.highlights != nullptr);
    TEST_CHECK(bat.names() == std::vector<std::string>{"stay.ex"});
    rest(std::chrono::milliseconds(300));
    TEST_CHECK(bat.names() == std::vector<std::string>{"stay.ex"});
    TEST_CHECK(!pane.preview.busy());
  }

  void missingHighlighterLeavesThePlainText() {
    const luciole::test::PathScope noPrograms("/nonexistent");
    Pane pane;
    const auto& view = pane.show("a.ex", kElixir, "text/plain");
    TEST_CHECK(view.status == luciole::PreviewStatus::Ready && view.text == kElixir);
    TEST_CHECK(!view.highlights && view.message.empty());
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
  colorsOfASupersededFileAreDropped();
  quickSelectionsStartNoHighlighter();
  aSelectionThatStaysStartsOneHighlighter();
  if (batIsInstalled()) {
    unknownLanguageIsColoredAfterItShows();
  } else {
    std::println("preview-engine: bat is not installed here, its rows are not checked");
  }
  std::println("preview-engine: all checks passed");
  return 0;
}
