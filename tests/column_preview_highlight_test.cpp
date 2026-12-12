#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "fake_bat.h"
#include "path_scope.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/highlighter_colors.h"
#include "ui/controls/label.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <print>
#include <string>
#include <thread>

// Text of a language the built-in highlighter does not know in the Workbench preview: it shows plain at once, and
// the external highlighter's colors follow without moving it. Real files, real workers, a real bat when installed.
namespace {
  using luciole::test::preview::Rig;
  using luciole::test::tiles::inkOfColor;
  using Clock = std::chrono::steady_clock;

  std::string elixir(int modules) {
    std::string out;
    for (int i = 0; i < modules; ++i) {
      out += "defmodule M" + std::to_string(i) + " do\n  def f(x), do: x + 1\nend\n\n";
    }
    return out;
  }

  void write(const luciole::test::preview::PreviewFiles& files, const char* name, const std::string& bytes) {
    std::ofstream(files.folder() / name, std::ios::binary) << bytes;
  }

  std::size_t keywordInk(const ::test::GlPixels& pixels) { return inkOfColor(pixels, palette.primary); }

  bool batIsInstalled() {
    const luciole::GString bat(g_find_program_in_path("bat"));
    return bat != nullptr;
  }

  const TextTileView& tilesOf(Rig& rig) {
    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr);
    return *tiles;
  }

  void colorsFollowThePlainText(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    write(files, "code.ex", elixir(120));
    Rig rig(capture, files);
    rig.show("code.ex", "text/plain");
    auto pixels = rig.settle(480, 360, 1.0F);
    TEST_CHECK(rig.preview->load()->showsText());
    auto* tiles = dynamic_cast<TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr);
    tiles->scrollTo(0, 400);
    pixels = rig.settle(480, 360, 1.0F);
    const float scrolled = tiles->scrollY();
    TEST_CHECK(scrolled > 100);
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (keywordInk(pixels) == 0 && Clock::now() < deadline) {
      pixels = rig.frame(480, 360, 1.0F);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(keywordInk(pixels) > 0);
    (void)rig.settle(480, 360, 1.0F);
    TEST_NEAR(tilesOf(rig).scrollY(), scrolled, 0.0F);
  }

  void withoutTheHighlighterTheTextStaysPlain(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    write(files, "plain.ex", elixir(40));
    const luciole::test::PathScope noPrograms("/nonexistent");
    {
      Rig rig(capture, files);
      rig.show("plain.ex", "text/plain");
      auto pixels = rig.settle(480, 360, 1.0F);
      const auto end = Clock::now() + std::chrono::milliseconds(300);
      while (Clock::now() < end) {
        pixels = rig.frame(480, 360, 1.0F);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      TEST_CHECK(luciole::test::tiles::inkIn(pixels, 0, 480, 0, 359) > 0);
      TEST_CHECK(keywordInk(pixels) == 0);
      TEST_CHECK(rig.view->statusBadge().label->text().empty());
    }
  }

  // The text load of one listed file, with the highlighter's wait given.
  std::unique_ptr<luciole::ColumnPreviewLoad> textLoadOf(Rig& rig, const char* name, std::chrono::milliseconds wait) {
    const auto& model = rig.browser.model();
    for (const auto id : model.rows()) {
      if (model.entry(id)->name == name) {
        luciole::ColumnPreviewRequest request{.entry = *model.entry(id), .kind = luciole::ColumnPreviewKind::Text};
        request.entry.contentType = luciole::InternedText("text/plain");
        request.highlighterDelay = wait;
        return luciole::startColumnPreviewLoad(
            *rig.view, request, {.text = &rig.text, .thumbnails = &rig.thumbnails}, [] {}
        );
      }
    }
    TEST_CHECK(false);
    return nullptr;
  }

  // Moving through files starts no highlighter: each load is gone before its selection has rested.
  void
  quickSelectionsStartNoHighlighter(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    for (int i = 0; i < 8; ++i) {
      write(files, ("quick" + std::to_string(i) + ".ex").c_str(), elixir(3));
    }
    luciole::test::FakeBat bat;
    Rig rig(capture, files);
    for (int i = 0; i < 8; ++i) {
      const auto load = textLoadOf(rig, ("quick" + std::to_string(i) + ".ex").c_str(), std::chrono::seconds(60));
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      while (load->status() != luciole::ColumnPreviewStatus::Shown && Clock::now() < deadline) {
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(load->status() == luciole::ColumnPreviewStatus::Shown);
      const auto rested = Clock::now() + std::chrono::milliseconds(30); // a held arrow key moves on about every 30 ms
      while (Clock::now() < rested) {
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    Rig::pump();
    TEST_CHECK(bat.starts() == 0);
  }

  // A file that stays the selection starts the highlighter once, and its colors come.
  void aSelectionThatStaysStartsOneHighlighter(
      ::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files
  ) {
    write(files, "stay.ex", elixir(60));
    luciole::test::FakeBat bat;
    Rig rig(capture, files);
    rig.show("stay.ex", "text/plain");
    auto pixels = rig.settle(480, 360, 1.0F);
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (keywordInk(pixels) == 0 && Clock::now() < deadline) {
      pixels = rig.frame(480, 360, 1.0F);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(keywordInk(pixels) > 0);
    (void)rig.settle(480, 360, 1.0F);
    TEST_CHECK(bat.starts() == 1);
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  withoutTheHighlighterTheTextStaysPlain(*capture, files);
  quickSelectionsStartNoHighlighter(*capture, files);
  aSelectionThatStaysStartsOneHighlighter(*capture, files);
  if (batIsInstalled()) {
    colorsFollowThePlainText(*capture, files);
  } else {
    std::println("column-preview-highlight: bat is not installed here, its rows are not checked");
  }
  std::println("column-preview-highlight: all checks passed");
  return 0;
}
