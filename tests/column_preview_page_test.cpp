#include "column_preview_page_rig.h"

// The page's own preview as a column slot shows it, laid out with the toolkit's text shaping and drawn offscreen:
// all its text at the one size its owner gives, below the list's, and nothing the slot's header already shows.
namespace {
  using namespace luciole::test::page;
  using luciole::ColumnPreviewPage;

  void textBelowTheList(::test::SceneCapture& capture, luciole::FileIconCache& icons, float scale) {
    ColumnPreviewPage page(icons);
    page.setTextSize(slotTextSize());
    page.sync(pdfSnapshot(), kWidth);
    const auto shown = show(capture, page, scale, "pdf");
    TEST_CHECK(!shown.labels.empty());
    for (const auto* label : shown.labels) {
      if (label->text().empty()) {
        continue;
      }
      TEST_NEAR(label->fontSize(), slotTextSize(), 0.001F);
      TEST_CHECK(label->fontSize() < kListTextSize);
    }
    // The facts the preview found, under a heading of the same size; facts meant for Properties stay out. The file's
    // place is the last, as in the side preview's Details.
    TEST_CHECK(shown.find("Details") != nullptr);
    TEST_CHECK(shown.find("Location") != nullptr && shown.find("/nowhere/page.pdf") != nullptr);
    TEST_CHECK(shown.badge == nullptr); // a file without a status shows no badge
    TEST_CHECK(shown.find("Pages") != nullptr && shown.find("1") != nullptr);
    TEST_CHECK(shown.find("Format") != nullptr && shown.find("PDF 1.4") != nullptr);
    TEST_CHECK(shown.find("Producer") == nullptr && shown.find("a writer") == nullptr);
    // The slot's header names the file and holds Open: neither repeats, and nothing closes the slot.
    TEST_CHECK(shown.find("page.pdf") == nullptr && shown.find("Preview") == nullptr);
    TEST_CHECK(shown.buttons.empty());
    // The picture is sized as the page asks for its pixels: the slot's width less the docked pane's margins and the
    // scrollbar, 260 - 24 - 3 - 8 = 225, in the page's shape, 225 * 300 / 225 tall; the page's own icon stays away.
    TEST_CHECK(shown.picture != nullptr && shown.icon == nullptr);
    if (shown.picture != nullptr) {
      TEST_NEAR(shown.picture->image().width(), 225, 0.5F);
      TEST_NEAR(shown.picture->image().height(), 300, 0.5F);
    }
    // The view stays inside the slot it was given.
    TEST_NEAR(page.width(), kWidth, 0.01F);
    TEST_NEAR(page.height(), kHeight, 0.01F);
  }

  void followsTheTextSize(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    ColumnPreviewPage page(icons);
    page.setTextSize(12);
    for (const float invalid :
         {0.0F, -3.0F, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      page.setTextSize(invalid);
    }
    TEST_NEAR(page.textSize(), 12, 0.001F);
    auto snapshot = pdfSnapshot();
    snapshot.image = nullptr;
    snapshot.metadata.clear();
    snapshot.message = "Truncated";
    snapshot.text = "first line\nsecond line";
    page.sync(snapshot, kWidth);
    const auto shown = show(capture, page, 1, "words");
    const auto* message = shown.find("Truncated");
    const auto* text = shown.find("first line\nsecond line");
    TEST_CHECK(message != nullptr && text != nullptr);
    TEST_NEAR(message->fontSize(), 12, 0.001F);
    TEST_NEAR(text->fontSize(), 12, 0.001F);
    // The status is the badge in the Details heading, not a line of its own; the file's place keeps the card.
    TEST_CHECK(shown.badge == message && shown.badgePill != nullptr);
    TEST_CHECK(shown.find("Details") != nullptr && shown.find("Location") != nullptr);
    TEST_CHECK(shown.find("Format") == nullptr);

    // A later size reaches every label.
    page.setTextSize(11);
    page.sync(pdfSnapshot(), kWidth);
    const auto again = show(capture, page, 1, "");
    for (const auto* label : again.labels) {
      if (!label->text().empty()) {
        TEST_NEAR(label->fontSize(), 11, 0.001F);
      }
    }
    TEST_CHECK(again.find("Truncated") == nullptr && again.badge == nullptr);
  }

  // The preview size is a factor on the text, the icon and the picture: at 300% they are three times as large, at 70%
  // seven tenths. The picture's box keeps the slot's width and, larger, its height, and the picture zooms inside it.
  void followsTheScale(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    ColumnPreviewPage page(icons);
    page.setTextSize(10);
    for (const float invalid :
         {0.0F, -1.0F, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      page.setScale(invalid);
    }
    TEST_NEAR(page.scale(), 1, 1e-6F);
    auto bare = pdfSnapshot();
    bare.image = nullptr;
    float iconAtHundred = 0;
    for (const float scale : {1.0F, 3.0F, 0.7F}) {
      page.setScale(scale);
      page.sync(bare, kWidth);
      const auto shown = show(capture, page, 1, "");
      TEST_NEAR(page.textSize(), 10, 1e-6F);
      for (const auto* label : shown.labels) {
        if (!label->text().empty()) {
          TEST_NEAR(label->fontSize(), 10 * scale, 0.001F);
        }
      }
      TEST_CHECK(shown.icon != nullptr && shown.picture == nullptr);
      if (scale == 1.0F) {
        iconAtHundred = shown.icon->width();
        TEST_NEAR(iconAtHundred, 96, 0.5F);
      } else {
        TEST_NEAR(shown.icon->width(), iconAtHundred * scale, 0.5F);
      }
    }
    page.setScale(1);
    page.sync(pdfSnapshot(), kWidth);
    const auto fitted = show(capture, page, 1, "");
    TEST_CHECK(fitted.picture != nullptr);
    const float boxHeight = fitted.picture->height();
    for (const float scale : {3.0F, 0.7F}) {
      page.setScale(scale);
      page.sync(pdfSnapshot(), kWidth);
      const auto shown = show(capture, page, 1, "");
      TEST_CHECK(shown.picture != nullptr && shown.picture->previewScale() == scale);
      TEST_NEAR(shown.picture->width(), fitted.picture->width(), 0.5F);
      if (scale > 1) {
        TEST_NEAR(shown.picture->height(), boxHeight, 0.5F);
        TEST_CHECK(shown.picture->maxScrollX() > 0 && shown.picture->maxScrollY() > 0);
      } else {
        TEST_NEAR(shown.picture->height(), ((boxHeight - 24) * 0.7F) + 24, 0.5F);
        TEST_CHECK(shown.picture->maxScrollX() == 0);
      }
    }
  }

  // At every size in a narrow pane the Details card is readable: no name or value is cut, a row too narrow for both
  // stacks the value under its name, and at 100% in a normal pane the rows stay side by side.
  void detailsReadAtEverySize(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    ColumnPreviewPage page(icons);
    page.setTextSize(slotTextSize());
    for (const int percent : {70, 100, 300}) {
      for (const int width : {240, 260, 460}) {
        page.setScale(static_cast<float>(percent) / 100);
        auto snapshot = pdfSnapshot();
        snapshot.metadata.push_back({.label = "Family", .value = "A long family name of a font"});
        page.sync(snapshot, static_cast<float>(width));
        (void)capture.capture(page, width, kHeight, 1);
        Shown shown;
        shown.collect(page);
        for (const auto* label : shown.labels) {
          const std::string text(label->text());
          const bool name = text == "Format" || text == "Pages" || text == "Location" || text == "Family";
          if (name) {
            // A name has the room for its whole text on one line.
            TEST_CHECK(label->width() + 0.6F >= capture.textWidth(text, label->fontSize()));
          }
        }
        // Side by side only while the card has room: the same test the page applies.
        const auto* format = shown.find("Format");
        TEST_CHECK(format != nullptr && format->parent() != nullptr);
        const bool stacked = format->parent()->height() > format->height() * 1.5F;
        TEST_CHECK(
            stacked
            == luciole::detailsRowStacks(static_cast<float>(width) - 16 - 11 - 24 - 2, page.textSize() * page.scale())
        );
        if (percent == 100 && width >= 260) {
          TEST_CHECK(!stacked);
        }
        if (percent == 300 && width == 240) {
          TEST_CHECK(stacked);
        }
      }
    }
  }

  // More facts than rows: the first ones show and the view does not grow past its slot.
  void manyFacts(::test::SceneCapture& capture, luciole::FileIconCache& icons) {
    ColumnPreviewPage page(icons);
    page.setTextSize(slotTextSize());
    auto snapshot = pdfSnapshot();
    snapshot.metadata.clear();
    for (std::size_t i = 0; i < ColumnPreviewPage::kMaxFacts + 8; ++i) {
      snapshot.metadata.push_back({.label = std::format("Fact {}", i), .value = std::format("value {}", i)});
    }
    page.sync(snapshot, kWidth);
    const auto shown = show(capture, page, 1, "many");
    TEST_CHECK(shown.find("Fact 0") != nullptr);
    TEST_CHECK(shown.find(std::format("Fact {}", ColumnPreviewPage::kMaxFacts - 1)) != nullptr);
    TEST_CHECK(shown.find(std::format("Fact {}", ColumnPreviewPage::kMaxFacts)) == nullptr);
    TEST_NEAR(page.height(), kHeight, 0.01F);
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
  for (const float scale : {1.0F, 1.5F}) {
    textBelowTheList(*capture, icons, scale);
  }
  followsTheTextSize(*capture, icons);
  followsTheScale(*capture, icons);
  detailsReadAtEverySize(*capture, icons);
  manyFacts(*capture, icons);
  std::println("column-preview-page: all checks passed");
  return 0;
}
