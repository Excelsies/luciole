#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/document_preview.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <chrono>
#include <cmath>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A Word or OpenDocument text in the Workbench preview: its text on the page card, read only, with the words of a
// document that cannot be shown in its place.
namespace {
  using luciole::ColumnPreviewKind;
  using luciole::ColumnPreviewStatus;
  using luciole::test::preview::Rig;
  using luciole::test::tiles::bytesOf;
  using luciole::test::tiles::distance;

  constexpr int kWidth = 300;
  constexpr int kHeight = 420;

  // Frames until the load has answered.
  void settleAnswer(Rig& rig) {
    const auto deadline = luciole::test::preview::Clock::now() + std::chrono::seconds(10);
    while ((rig.preview->load() == nullptr || rig.preview->load()->status() == ColumnPreviewStatus::Loading)
           && luciole::test::preview::Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1.0F);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(rig.preview->load() != nullptr && rig.preview->load()->status() != ColumnPreviewStatus::Loading);
  }

  // Pixels near `color` in the card.
  std::size_t pixelsNear(const ::test::GlPixels& pixels, const Color& color) {
    const auto wanted = bytesOf(color);
    std::size_t count = 0;
    for (int y = 0; y < pixels.height; ++y) {
      for (int x = 0; x < pixels.width; ++x) {
        count += distance(pixels.at(x, y), wanted) < 40 ? 1 : 0;
      }
    }
    return count;
  }

  const std::string& badge(const Rig& rig) { return rig.view->statusBadge().label->text(); }

  void aWordDocumentShowsItsText(Rig& rig) {
    rig.show("letter.docx");
    const auto pixels = rig.settle(kWidth, kHeight, 1.0F);
    TEST_CHECK(rig.preview->kind() == ColumnPreviewKind::Document);
    const auto* load = rig.preview->load();
    TEST_CHECK(load != nullptr && load->status() == ColumnPreviewStatus::Shown);
    // Read only: neither the text editor nor the table editor is offered.
    TEST_CHECK(!load->showsText() && !load->showsTable());
    TEST_CHECK(rig.view->message().empty() && badge(rig).empty());

    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr && tiles->layoutRevision() > 0 && tiles->residentTiles() > 0);
    TEST_CHECK(tiles->message().empty());
    // The text is drawn, and the heading in the heading color.
    const auto* card = tiles->parent();
    TEST_CHECK(card != nullptr && card->parent() != nullptr);
    TEST_CHECK(luciole::test::tiles::inkIn(pixels, 8, kWidth - 8, 20, kHeight - 20) > 400);
    TEST_CHECK(pixelsNear(pixels, palette.primary) > 40);
    // The card is as tall as the text, not as the pane.
    const float room = card->parent()->height() - (2 * Style::spaceSm);
    std::println("letter.docx: card {} of {} high", card->height(), room);
    TEST_CHECK(card->height() < room - 20.0F);
    TEST_CHECK(tiles->maxScrollY() == 0.0F);
  }

  void anOpenDocumentShowsItsText(Rig& rig) {
    rig.show("notes.odt");
    const auto pixels = rig.settle(kWidth, kHeight, 1.0F);
    TEST_CHECK(rig.preview->kind() == ColumnPreviewKind::Document);
    TEST_CHECK(rig.preview->load()->status() == ColumnPreviewStatus::Shown);
    TEST_CHECK(!rig.preview->load()->showsText() && !rig.preview->load()->showsTable());
    TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(luciole::test::tiles::inkIn(pixels, 8, kWidth - 8, 20, kHeight - 20) > 400);
    TEST_CHECK(pixelsNear(pixels, palette.primary) > 40);
  }

  void theTextSizeFollowsThePreviewSize(Rig& rig) {
    rig.show("letter.docx");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr);
    const float before = tiles->textSize();
    rig.preview->setPreviewSize(150);
    TEST_CHECK(tiles->textSize() > before);
    rig.preview->setPreviewSize(100);
    TEST_NEAR(tiles->textSize(), before, 0.01F);
  }

  void longDocumentsAreCut(Rig& rig) {
    rig.show("long.docx");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    TEST_CHECK(rig.preview->load()->status() == ColumnPreviewStatus::Shown);
    TEST_CHECK(badge(rig) == "Truncated");
    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr && tiles->message() == "Showing the first 2000 lines");
    TEST_CHECK(!rig.preview->load()->showsText());
  }

  void documentsThatShowNoText(Rig& rig) {
    struct Case {
      std::string_view name;
      std::string_view sentence;
      std::string_view label;
      ColumnPreviewStatus status;
    };
    const std::vector<Case> cases{
        {"broken.docx", "This document could not be read.", "Read error", ColumnPreviewStatus::Failed},
        {"locked.docx", "This document is password protected, so its text is not shown.", "Password needed",
         ColumnPreviewStatus::Failed},
        {"empty.docx", "This document file is empty.", "Empty", ColumnPreviewStatus::Failed},
        {"secret.docx", "This file holds a private key, so it is not shown.", "Private key",
         ColumnPreviewStatus::Failed},
        {"blank.docx", "This document has no text.", "Empty", ColumnPreviewStatus::Shown},
    };
    for (const auto& item : cases) {
      rig.show(item.name);
      settleAnswer(rig);
      TEST_CHECK(rig.preview->kind() == ColumnPreviewKind::Document);
      TEST_CHECK(rig.preview->load()->status() == item.status);
      TEST_CHECK(rig.view->message() == item.sentence);
      TEST_CHECK(rig.view->content() == nullptr);
      TEST_CHECK(badge(rig) == item.label);
      TEST_CHECK(!rig.preview->load()->showsText() && !rig.preview->load()->showsTable());
    }
    // The badge of a problem shows as one.
    rig.show("broken.docx");
    settleAnswer(rig);
    TEST_CHECK(luciole::isProblemBadge("Read error") && !luciole::isProblemBadge("Password needed"));
  }

  void anotherFileTakesTheDocumentsPlace(Rig& rig) {
    rig.show("letter.docx");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    rig.show("broken.docx");
    settleAnswer(rig);
    TEST_CHECK(rig.view->content() == nullptr && badge(rig) == "Read error");
    rig.show("notes.md");
    (void)rig.settle(kWidth, kHeight, 1.0F);
    TEST_CHECK(badge(rig).empty() && rig.view->message().empty());
    TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(rig.preview->load()->showsText());
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--document-preview-worker") {
    return luciole::runDocumentPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  Rig rig(*capture, files);
  aWordDocumentShowsItsText(rig);
  anOpenDocumentShowsItsText(rig);
  theTextSizeFollowsThePreviewSize(rig);
  longDocumentsAreCut(rig);
  documentsThatShowNoText(rig);
  anotherFileTakesTheDocumentsPlace(rig);
  std::println("column-preview-document: all checks passed");
  return 0;
}
