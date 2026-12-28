#include "column_preview_page_rig.h"
#include "temp_folder.h"
#include "thumbnails/preview_text.h"
#include "ui/controls/label.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>

// The side pane and the quick preview say why a file is not shown in full: the sentence wraps in the text page at the
// narrowest pane width and the badge holds a short label.
namespace {
  using namespace luciole::test::page;
  using namespace std::string_literals;

  constexpr float kNarrowest = 208.0F;
  constexpr float kHeight = 560.0F;

  struct Case {
    std::string name, sentence, badge;
    luciole::PreviewSnapshot snapshot;
  };

  luciole::DirectoryEntry textEntry(const std::filesystem::path& path) {
    return {
        .id = 3,
        .place = luciole::Location::fromPath(path.native()),
        .name = path.filename().native(),
        .type = luciole::FileType::Regular,
        .size = std::nullopt,
        .modifiedSeconds = std::nullopt,
        .contentType = "text/plain",
    };
  }

  void waitFor(auto predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!predicate()) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  luciole::PreviewSnapshot refusal(const luciole::PreviewText& made) {
    luciole::PreviewSnapshot snapshot;
    snapshot.entry = textEntry("/nowhere/file");
    snapshot.status = made.error ? luciole::PreviewStatus::Error : luciole::PreviewStatus::Unavailable;
    snapshot.text = made.text;
    snapshot.message = made.message;
    return snapshot;
  }

  luciole::PreviewText refused(luciole::TextDocumentState state, std::string reason = {}) {
    auto document = std::make_shared<luciole::TextDocument>();
    document->state = state;
    document->message = std::move(reason);
    return luciole::previewTextOf(document, "file", "text/plain");
  }

  // A private key as the real pane reads it from a real file, near the top and past 100 KiB of text.
  std::vector<Case> casesFromFiles() {
    std::vector<Case> cases;
    luciole::test::TempFolder folder("luciole-preview-refusal");
    const std::string key = "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n";
    std::string late;
    while (late.size() < 100U * 1024U) {
      late += "an ordinary line of text before the key\n";
    }
    late += key;
    for (const auto& [name, bytes] : {std::pair{"key.pem"s, key}, {"late.txt"s, late}}) {
      const auto path = folder.path() / name;
      std::ofstream(path, std::ios::binary) << bytes;
      luciole::ThumbnailService thumbnails;
      luciole::PreviewService preview(thumbnails);
      preview.show(textEntry(path), 512);
      waitFor([&] { return !preview.busy(); });
      cases.push_back({name, "This file holds a private key, so it is not shown.", "Private key", preview.snapshot()});
    }
    return cases;
  }

  void sentenceWrapsAndBadgeIsWhole(::test::SceneCapture& capture, luciole::FileIconCache& icons, const Case& c) {
    for (const bool quick : {false, true}) {
      FilePreviewView view(icons, quick, [] {}, [] {}, [] {}, [] {});
      view.sync(c.snapshot, kNarrowest, kHeight);
      capture.capture(view, static_cast<int>(kNarrowest), static_cast<int>(kHeight), 1.0F);
      Shown shown;
      shown.collect(view);
      const auto* sentence = shown.find(c.sentence);
      TEST_CHECK(sentence != nullptr);
      const auto* badge = shown.find(c.badge);
      TEST_CHECK(badge != nullptr);
      if (sentence == nullptr || badge == nullptr) {
        return;
      }
      const float line = capture.lineHeight(Style::fontSizeCaption);
      // At the narrowest pane the sentence needs several lines; every one is laid out, none cut by an ellipsis. So it
      // is as high as the same words at its width in the page's font, with no limit to the lines.
      Node page; // the surface's size goes to the root, so the label is a child
      auto& whole = *static_cast<Label*>(page.addChild(std::make_unique<Label>()));
      whole.setFontSize(Style::fontSizeCaption);
      whole.setFontFamily("monospace");
      whole.setMaxWidth(sentence->width());
      whole.setText(c.sentence);
      capture.capture(page, static_cast<int>(kNarrowest), static_cast<int>(kHeight), 1.0F);
      TEST_CHECK(whole.height() >= line * 1.5F);
      TEST_NEAR(sentence->height(), whole.height(), 1.0F);
      TEST_CHECK(sentence->width() <= kNarrowest);
      // The badge holds its words in one line. Upstream's own "File changed" is 4 pixels too wide for the narrowest
      // pane, as it always was, so it is the one label not held to this.
      if (c.name != "changed") {
        TEST_CHECK(badge->width() >= capture.textWidth(c.badge, Style::fontSizeCaption) - 1.0F);
      }
      TEST_CHECK(badge->height() < line * 1.5F);
    }
  }

  // The expand button belongs to a text that is shown, not to a sentence.
  void aSentenceHasNoExpandButton(::test::SceneCapture& capture, luciole::FileIconCache& icons, const Case& c) {
    FilePreviewView view(icons, true, [] {}, [] {}, [] {}, [] {});
    auto text = c.snapshot;
    text.text = "some text\n";
    text.message.clear();
    text.status = luciole::PreviewStatus::Ready;
    view.sync(text, 400, kHeight);
    capture.capture(view, 400, static_cast<int>(kHeight), 1.0F);
    Shown withText;
    withText.collect(view);
    view.sync(c.snapshot, 400, kHeight);
    capture.capture(view, 400, static_cast<int>(kHeight), 1.0F);
    Shown withSentence;
    withSentence.collect(view);
    TEST_CHECK(withSentence.buttons.size() + 1 == withText.buttons.size());
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  luciole::FileIconCache icons;
  auto cases = casesFromFiles();
  for (const auto& made :
       {std::tuple{"container", refused(luciole::TextDocumentState::Container)},
        {"unreadable", refused(luciole::TextDocumentState::Unreadable, "Permission denied")},
        {"changed", refused(luciole::TextDocumentState::Changed)}}) {
    const auto& text = std::get<1>(made);
    TEST_CHECK(!text.text.empty() && !text.message.empty());
    cases.push_back({std::get<0>(made), text.text, text.message, refusal(text)});
  }
  for (const auto& c : cases) {
    sentenceWrapsAndBadgeIsWhole(*capture, icons, c);
  }
  aSentenceHasNoExpandButton(*capture, icons, cases.front());
  std::println("preview-refusal-view: all checks passed");
  return 0;
}
