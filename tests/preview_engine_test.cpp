#include "fs/gio_interop.h"
#include "i18n/i18n.h"
#include "temp_folder.h"
#include "test_check.h"
#include "thumbnails/preview_service.h"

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
} // namespace

int main() {
  legacyAndWideEncodingsShowAsText();
  refusalsSayWhy();
  keyPastTheOldWindowIsRefused();
  knownLanguagesAreColoredWithoutTheExternalHighlighter();
  emptyAndCutFilesNameThemselves();
  std::println("preview-engine: all checks passed");
  return 0;
}
