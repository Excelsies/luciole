#include "i18n/i18n.h"
#include "png_writer.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_clear.h"
#include "text_tile_view_rig.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/workbench/column_preview_content.h"
#include "ui/workbench/column_preview_view.h"
#include "ui/workbench/list_rows.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <string>

// The column preview's header drawn offscreen with real text at the narrowest widths, for a file, a sound and a file
// being edited with unsaved changes. The images are kept when LUCIOLE_CAPTURE_DIR names a folder.
namespace {
  using luciole::ColumnPreviewEditBar;
  using luciole::ColumnPreviewView;

  constexpr int kHeight = 220;
  constexpr float kListText = 13;

  struct Look {
    const char* name;
    bool media;
    ColumnPreviewEditBar bar;
  };

  void drawn(::test::SceneCapture& capture, const Look& look, int width) {
    ColumnPreviewView view;
    view.setTextSize(luciole::quietTextSize(kListText, 0));
    view.setFile("recording of the weekly meeting.wav", "WAV audio");
    view.setFacts("344.6 KiB · 2026-11-19 19:06");
    view.setSizeAvailable(!look.media, "Video and sound are always fitted to the pane.");
    view.setEditBar(look.bar);
    // The slot's height follows the text it holds.
    const int height = static_cast<int>(static_cast<float>(kHeight) * capture.textScale());
    const auto pixels = capture.capture(view, width, height, 1);
    TEST_CHECK(pixels.width == width && pixels.height == height);
    ::test::expectTextClear(view, capture.textScale());
    // The view fills its capture: nothing of the header is laid out past its right edge.
    for (const Node* part : std::array<const Node*, 3>{&view.openButton(), &view.nameLabel(), &view.largerButton()}) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(part, x, y);
      TEST_CHECK(x >= 0 && x + part->width() <= static_cast<float>(width) + 0.01F);
    }
    if (const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR"); dir != nullptr && dir[0] != '\0') {
      const auto path =
          std::filesystem::path(dir) / std::format("header_{}_{}_{:.2f}.png", look.name, width, capture.textScale());
      TEST_CHECK(::test::writePng(pixels, path));
      std::println("wrote {}", path.string());
    }
  }

  // A sentence wraps onto as many lines as it needs at 300% in a narrow pane, never cut short.
  void sentencesWrapWhole(::test::SceneCapture& capture) {
    ColumnPreviewView view;
    view.setTextSize(luciole::quietTextSize(kListText, 0));
    view.setFile("sound.caf", "Audio");
    view.showMessage(
        "The Apple Core Audio Format demuxer is not installed, so this file cannot be played. "
        "This model uses Draco or meshopt compression, which this build does not read."
    );
    view.setPreviewSize(300);
    (void)capture.capture(view, 240, 420, 1);
    const auto& label = view.messageLabel();
    const float lines = capture.textWidth(view.message(), label.fontSize()) / label.width();
    // Every line it needs is laid out.
    TEST_CHECK(label.height() >= lines * label.fontSize());
    TEST_CHECK(label.height() > label.fontSize() * 8);
  }

  // The encoding stays in the facts line where the date is cut first.
  void encodingSurvivesNarrowFacts(::test::SceneCapture& capture) {
    for (const int width : {260, 300}) {
      ColumnPreviewView view;
      view.setTextSize(luciole::quietTextSize(kListText, 0));
      view.setFile("recording of the weekly meeting.txt", "Plain text");
      view.setFacts(
          luciole::columnPreviewFactsText(
              {.bytes = 148, .modified = 1'794'994'200, .lines = 3, .encoding = "UTF-16 LE"}
          )
      );
      (void)capture.capture(view, width, 220, 1);
      const auto& label = view.factsLabel();
      TEST_CHECK(label.width() + 0.5F >= capture.textWidth("148 bytes · UTF-16 LE", label.fontSize()));
    }
  }
  // The sentences under the Enable Editing button of a file shown through another encoding, at the room a preview has
  // in the three window sizes, with the encoding row above them: each is one line, and the text area keeps three
  // lines of text.
  void editNoticeIsOneLine(::test::SceneCapture& capture) {
    struct Pane {
      const char* window;
      int width;
      int height;
    };
    for (const char* key :
         {"app.preview-edit-controller.editing-needs-this-file-shown-as-utf-8",
          "app.preview-edit-controller.only-utf-8-files-can-be-edited"}) {
      const std::string sentence = i18n::tr(key);
      for (const auto& pane : {Pane{"1400x900", 265, 798}, Pane{"1150x800", 340, 241}, Pane{"1000x700", 302, 203}}) {
        ColumnPreviewView view;
        view.setTextSize(luciole::quietTextSize(kListText, 0));
        view.setFile("notes.txt", "Plain text document");
        view.setFacts("1.0 KiB · 2026-11-18 09:30 · Windows-1252");
        view.encodingRow().setEncoding({.candidates = {"WINDOWS-1252", "ISO-8859-1"}, .chosen = "WINDOWS-1252"});
        view.setContent(std::make_unique<Flex>());
        view.setEditBar({.shown = true, .enableAvailable = false, .reason = sentence, .notice = sentence});
        (void)capture.capture(view, pane.width, pane.height, 1);
        const auto& notice = view.noticeLabel();
        const float line = notice.fontSize();
        std::println(
            "{} pane {}x{}: \"{}\" text width {}, notice {}x{}, text area {}", pane.window, pane.width, pane.height,
            sentence, capture.textWidth(sentence, line), notice.width(), notice.height(), view.content()->height()
        );
        TEST_CHECK(capture.textWidth(sentence, line) <= notice.width());
        TEST_CHECK(notice.height() < 2.0F * line);
        if (pane.height < 250) {
          TEST_CHECK(view.content()->height() >= 3.0F * 1.5F * line);
        }
      }
    }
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
  const std::array<Look, 3> looks{{
      {"file", false, {.shown = true, .enableAvailable = true}},
      {"sound", true, {}},
      {"editing", false, {.shown = true, .editing = true, .saveAvailable = true, .unsaved = true}},
  }};
  // The text scale of a 16 pt system font, 21.33 px over the 14 px body size.
  for (const float textScale : {1.0F, 44.0F / 42.0F, 16.0F * 96.0F / 72.0F / 14.0F, 2.0F}) {
    capture->setTextScale(textScale);
    for (const auto& look : looks) {
      for (const int width : {140, 165, 185}) {
        drawn(*capture, look, width);
      }
    }
  }
  sentencesWrapWhole(*capture);
  encodingSurvivesNarrowFacts(*capture);
  capture->setTextScale(1.0F);
  editNoticeIsOneLine(*capture);
  std::println("column-preview-header-pixels: all checks passed");
  return 0;
}
