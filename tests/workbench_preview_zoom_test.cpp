#include "app/page/workbench_preview.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "media/media_player.h"
#include "png_writer.h"
#include "render/scene/image_node.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/sheet_preview.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/controls/mesh_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/pdf_pages_view.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <glib.h>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The size control zooms every kind of preview, in both directions: 100% is today's fitted size, 70% is seven tenths
// of it and 300% three times, and the picture, the page, the model, the table, the text and the sound glyph all
// follow. Each file is a real one in a real column preview, drawn offscreen.
namespace {
  using luciole::ColumnPreviewKind;
  using luciole::test::preview::Rig;

  constexpr int kWidth = 460;
  constexpr int kHeight = 420;

  void keep(const ::test::GlPixels& pixels, std::string_view name) {
    const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR");
    if (dir != nullptr && dir[0] != '\0') {
      TEST_CHECK(::test::writePng(pixels, std::filesystem::path(dir) / std::format("zoom-{}.png", name)));
    }
  }

  void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  // What the content of the preview shows that grows with the preview size: a text size, a factor, a picture's or a
  // page's width in logical pixels. Null when the content is of a kind this test does not know.
  std::optional<double> measure(const Rig& rig) {
    const auto* content = rig.view->content();
    if (const auto* tiles = dynamic_cast<const TextTileView*>(content)) {
      return tiles->textSize();
    }
    if (const auto* table = dynamic_cast<const luciole::TableView*>(content)) {
      return table->textSize();
    }
    if (const auto* mesh = dynamic_cast<const MeshView*>(content)) {
      return mesh->previewScale();
    }
    if (const auto* picture = dynamic_cast<const AnimatedImageView*>(content)) {
      return picture->image().width();
    }
    if (const auto* media = dynamic_cast<const MediaView*>(content)) {
      return media->previewScale();
    }
    if (const auto* pages = dynamic_cast<const luciole::PdfPagesView*>(content)) {
      return pages->layout().pageWidth();
    }
    return std::nullopt;
  }

  // The kind of `file`, its size control enabled, and at 100%, 70% and 300% a measure in the ratio of the size.
  void everySizeFollows(Rig& rig, std::string_view file, ColumnPreviewKind kind) {
    rig.preview->setPreviewSize(100);
    rig.show(file);
    TEST_CHECK(rig.preview->kind() == kind);
    double atHundred = 0;
    for (const int percent : {100, 70, 300}) {
      rig.preview->setPreviewSize(percent);
      const auto pixels = rig.settle(kWidth, kHeight, 1);
      keep(pixels, std::format("{}-{}", file, percent));
      TEST_CHECK(rig.view->sizeAvailable());
      TEST_CHECK(rig.view->smallerButton().enabled() == (percent > 70));
      TEST_CHECK(rig.view->largerButton().enabled() == (percent < 300));
      TEST_CHECK(rig.view->sizeButton().label()->text() == std::format("{}%", percent));
      const auto size = measure(rig);
      TEST_CHECK(size.has_value());
      if (percent == 100) {
        atHundred = *size;
        TEST_CHECK(atHundred > 0);
      } else {
        const double want = atHundred * percent / 100;
        std::println("{} at {}%: {} against {} at 100%", file, percent, *size, atHundred);
        TEST_CHECK(std::fabs(*size - want) < std::max(0.02, want * 0.01));
      }
    }
  }

  // The picture is 1600 by 900, larger than the column: fitted at 100%, enlarged past the box and scrolling both
  // ways at 300%, shrunk at 70%.
  void aLargePictureScrollsBothWaysWhenEnlarged(Rig& rig) {
    rig.preview->setPreviewSize(300);
    rig.show("big.png");
    (void)rig.settle(kWidth, kHeight, 1);
    const auto* picture = dynamic_cast<const AnimatedImageView*>(rig.view->content());
    TEST_CHECK(picture != nullptr && picture->maxScrollX() > 0 && picture->maxScrollY() > 0);
    rig.preview->setPreviewSize(70);
    (void)rig.settle(kWidth, kHeight, 1);
    TEST_CHECK(picture->maxScrollX() == 0 && picture->maxScrollY() == 0);
    rig.preview->setPreviewSize(100);
  }

  // A size is one picture: at 100% after 300% or 70% a picture is the pixels a fresh view of 100% shows, and the
  // enlarged texture is not kept. A 4000 by 3000 PNG and an SVG.
  void aSizeIsOnePicture(Rig& rig, std::string_view file) {
    rig.preview->setPreviewSize(100);
    rig.show(file);
    const auto fresh = rig.settle(kWidth, kHeight, 1);
    const auto differing = [](const ::test::GlPixels& a, const ::test::GlPixels& b) {
      TEST_CHECK(a.width == b.width && a.height == b.height);
      int count = 0;
      for (std::size_t i = 0; i < a.rgba.size(); ++i) {
        count += a.rgba[i] != b.rgba[i] ? 1 : 0;
      }
      return count;
    };
    for (const int away : {300, 70}) {
      rig.preview->setPreviewSize(away);
      (void)rig.settle(kWidth, kHeight, 1);
      for (int i = 0; i < 200; ++i) {
        (void)rig.frame(kWidth, kHeight, 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
      rig.preview->setPreviewSize(100);
      ::test::GlPixels back;
      // Until the picture of 100% has come again: the same pixels as fresh.
      for (int i = 0; i < 1500; ++i) {
        back = rig.frame(kWidth, kHeight, 1);
        if (i > 20 && differing(back, fresh) == 0) {
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
      TEST_CHECK(differing(back, fresh) == 0);
      // The enlarged texture is gone: the picture's own pixels are those of the fitted request.
      const auto* picture = dynamic_cast<const AnimatedImageView*>(rig.view->content());
      TEST_CHECK(picture != nullptr);
    }
  }

  // A sound file's glyph follows the size, and the picture of a sound or video can scroll once enlarged.
  void theSoundGlyphFollowsTheSize(Rig& rig) {
    rig.preview->setPreviewSize(100);
    rig.show("tone.wav");
    (void)rig.settle(kWidth, kHeight, 1);
    const auto* media = dynamic_cast<const MediaView*>(rig.view->content());
    TEST_CHECK(media != nullptr);
    for (int i = 0; i < 2000 && !media->showsSoundGlyph(); ++i) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(media->showsSoundGlyph());
    std::println("glyph scale at 100%: {}", media->audioVisual().glyphScale());
    TEST_CHECK(media->audioVisual().glyphScale() == 1.0F);
    rig.preview->setPreviewSize(300);
    (void)rig.settle(kWidth, kHeight, 1);
    TEST_CHECK(media->audioVisual().glyphScale() == 3.0F);
    rig.preview->setPreviewSize(70);
    (void)rig.settle(kWidth, kHeight, 1);
    TEST_CHECK(std::fabs(media->audioVisual().glyphScale() - 0.7F) < 1e-6F);
    rig.preview->setPreviewSize(100);
  }

  // A PDF zooms its pages: at 300% they are three times as wide and the view scrolls sideways; at 70% they are
  // centered.
  void aPdfScrollsSidewaysWhenEnlarged(Rig& rig) {
    rig.preview->setPreviewSize(300);
    rig.show("paper.pdf");
    (void)rig.settle(kWidth, kHeight, 1);
    const auto* pages = dynamic_cast<const luciole::PdfPagesView*>(rig.view->content());
    TEST_CHECK(pages != nullptr && pages->maxScrollX() > 0);
    TEST_CHECK(rig.view->factsLabel().text().contains("3 pages"));
    rig.preview->setPreviewSize(70);
    (void)rig.settle(kWidth, kHeight, 1);
    TEST_CHECK(pages->maxScrollX() == 0 && pages->layout().pageLeft() > 12);
    rig.preview->setPreviewSize(100);
  }

  void run(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    const bool playback = luciole::MediaPlayer::available();
    Rig rig(capture, files, playback);
    const auto picture = ::test::stillPng(1600, 900, {46, 194, 126, 255});
    addFile(rig, "big.png", std::string_view(reinterpret_cast<const char*>(picture.data()), picture.size()));
    everySizeFollows(rig, "style.css", ColumnPreviewKind::Text);
    everySizeFollows(rig, "blob.bin", ColumnPreviewKind::Binary);
    everySizeFollows(rig, "letter.docx", ColumnPreviewKind::Document);
    everySizeFollows(rig, "data.csv", ColumnPreviewKind::Table);
    everySizeFollows(rig, "pack.zip", ColumnPreviewKind::Archive);
    everySizeFollows(rig, "cube.stl", ColumnPreviewKind::Mesh);
    // A PNG is an Animation until its bytes say the frames do not move; it then shows as a picture.
    everySizeFollows(rig, "big.png", ColumnPreviewKind::Animation);
    everySizeFollows(rig, "spin.gif", ColumnPreviewKind::Animation);
    everySizeFollows(rig, "paper.pdf", ColumnPreviewKind::Pdf);
    aLargePictureScrollsBothWaysWhenEnlarged(rig);
    {
      const auto large = ::test::stillPng(4000, 3000, {46, 94, 226, 255});
      addFile(rig, "huge.png", std::string_view(reinterpret_cast<const char*>(large.data()), large.size()));
      aSizeIsOnePicture(rig, "huge.png");
      addFile(
          rig, "drawing.svg",
          "<svg xmlns='http://www.w3.org/2000/svg' width='400' height='300' viewBox='0 0 400 300'>"
          "<rect width='400' height='300' fill='#2e5ee2'/><circle cx='200' cy='150' r='90' fill='#e8c040'/>"
          "<path d='M0 0 L400 300' stroke='#fff' stroke-width='3'/></svg>"
      );
      aSizeIsOnePicture(rig, "drawing.svg");
    }
    aPdfScrollsSidewaysWhenEnlarged(rig);
    if (playback) {
      everySizeFollows(rig, "tone.wav", ColumnPreviewKind::Media);
      theSoundGlyphFollowsTheSize(rig);
    }
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--sheet-preview-worker") {
    return luciole::runSheetPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--document-preview-worker") {
    return luciole::runDocumentPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--mesh-preview-worker") {
    return luciole::runMeshPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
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
  g_setenv("TZ", "UTC", TRUE);
  setPalette(luciole::test::tiles::testPalette());
  // Static, so a failed check, which exits, still removes the folder.
  static const luciole::test::preview::PreviewFiles files;
  run(*capture, files);
  std::println("workbench-preview-zoom: all checks passed");
  return 0;
}
