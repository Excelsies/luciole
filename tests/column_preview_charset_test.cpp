#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"

#include <chrono>
#include <fstream>
#include <print>
#include <string>
#include <thread>

// Text in a legacy encoding in the Workbench preview, read from real files by the real workers: the encoding the
// preview takes, the choice of another through the view's callback, and the choice kept for the file.
namespace {
  using luciole::test::preview::Rig;
  using Clock = std::chrono::steady_clock;

  const std::string kLatin =
      "caf\xE9 \x93quoted\x94 \x80 5\ncaf\xE9 \x93quoted\x94 \x80 5\ncaf\xE9 \x93quoted\x94 \x80 5\n";

  void write(const luciole::test::preview::PreviewFiles& files, const char* name, const std::string& bytes) {
    std::ofstream(files.folder() / name, std::ios::binary) << bytes;
  }

  // Frames until the row names `charset`, or fails.
  void waitForEncoding(Rig& rig, const std::string& charset) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (rig.view->encodingRow().encoding().chosen != charset && Clock::now() < deadline) {
      (void)rig.frame(480, 360, 1.0F);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(rig.view->encodingRow().encoding().chosen == charset);
    (void)rig.settle(480, 360, 1.0F);
  }

  void
  readsLegacyTextAndSwapsEncodings(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    write(files, "latin.txt", kLatin);
    write(files, "plain.txt", "caf\xC3\xA9\n");
    Rig rig(capture, files);
    rig.show("latin.txt");
    waitForEncoding(rig, "WINDOWS-1252");
    const auto& row = rig.view->encodingRow();
    TEST_CHECK(!row.encoding().candidates.empty() && row.encoding().candidates.front() == "WINDOWS-1252");
    TEST_CHECK(rig.view->factsLabel().text().contains("Windows-1252"));
    TEST_CHECK(rig.preview->load()->showsText());

    // Another encoding reads the same bytes again.
    rig.view->encodingRow().onChosen("ISO-8859-1");
    waitForEncoding(rig, "ISO-8859-1");
    TEST_CHECK(rig.view->factsLabel().text().contains("ISO-8859-1"));

    // One that cannot read them says where the bytes stop being it, and the row stays to choose again.
    rig.view->encodingRow().onChosen("UTF-8");
    waitForEncoding(rig, "UTF-8");
    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(
        tiles != nullptr && tiles->message() == "This file is not valid UTF-8 text: it stops being UTF-8 at byte 4."
    );
    TEST_CHECK(row.encoding().candidates.size() > 1);
    // The facts line goes on naming the encoding that was chosen, and the badge says why there is no text.
    TEST_CHECK(rig.view->factsLabel().text().contains("UTF-8"));
    TEST_CHECK(rig.view->statusBadge().label->text() == "Wrong encoding");

    // The choice is kept for the file: another file in between does not lose it.
    rig.view->encodingRow().onChosen("KOI8-R");
    waitForEncoding(rig, "KOI8-R");
    rig.show("plain.txt");
    waitForEncoding(rig, "UTF-8");
    TEST_CHECK(row.encoding().candidates == std::vector<std::string>{"UTF-8"});
    TEST_CHECK(!rig.view->factsLabel().text().contains("UTF-8"));
    rig.show("latin.txt");
    waitForEncoding(rig, "KOI8-R");
  }

  // The listing's entry of `name` with another size, as a file replaced under the same name lists.
  void showChanged(Rig& rig, std::string_view name) {
    const auto& model = rig.browser.model();
    for (const auto id : model.rows()) {
      if (model.entry(id)->name == name) {
        auto entry = *model.entry(id);
        entry.size = entry.size.value_or(0) + 1;
        rig.preview->follow(
            luciole::WorkbenchPreviewTarget{
                .previewed = {.entry = entry, .typeLabel = std::string(model.typeLabel(id))},
                .slot = 0,
                .rested = true,
                .posterPixels = 512,
            },
            true
        );
        return;
      }
    }
    TEST_CHECK(false);
  }

  void forgetsAChoiceForAChangedFile(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    write(files, "latin.txt", kLatin);
    Rig rig(capture, files);
    rig.show("latin.txt");
    waitForEncoding(rig, "WINDOWS-1252");
    rig.view->encodingRow().onChosen("KOI8-R");
    waitForEncoding(rig, "KOI8-R");
    showChanged(rig, "latin.txt");
    waitForEncoding(rig, "WINDOWS-1252");
  }

  // A choice that gives bytes keeps the row, and is not kept for the next time.
  void forgetsAChoiceThatGivesBytes(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    write(files, "wide.txt", std::string("c\0a\0f\0\xE9\0\n\0", 10));
    write(files, "plain.txt", "caf\xC3\xA9\n");
    Rig rig(capture, files);
    rig.show("wide.txt");
    waitForEncoding(rig, "UTF-16LE");
    rig.view->encodingRow().onChosen("WINDOWS-1252");
    waitForEncoding(rig, "WINDOWS-1252");
    TEST_CHECK(rig.view->encodingRow().otherSelect().selectedText() == "Windows-1252");
    rig.show("plain.txt");
    waitForEncoding(rig, "UTF-8");
    rig.show("wide.txt");
    waitForEncoding(rig, "UTF-16LE");
  }

  void zoomsDecodedText(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    write(files, "latin.txt", kLatin);
    Rig rig(capture, files);
    rig.show("latin.txt");
    waitForEncoding(rig, "WINDOWS-1252");
    const auto* tiles = dynamic_cast<const TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr);
    const float base = tiles->textSize();
    rig.preview->setPreviewSize(150);
    (void)rig.settle(480, 360, 1.0F);
    TEST_CHECK(tiles->textSize() > base * 1.4F && tiles->textSize() < base * 1.6F);
    TEST_CHECK(rig.view->encodingRow().encoding().chosen == "WINDOWS-1252");
  }

  void binaryHasNoRow(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    Rig rig(capture, files);
    rig.show("blob.bin");
    (void)rig.settle(480, 360, 1.0F);
    TEST_CHECK(rig.view->encodingRow().encoding().chosen.empty());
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
  readsLegacyTextAndSwapsEncodings(*capture, files);
  forgetsAChoiceForAChangedFile(*capture, files);
  forgetsAChoiceThatGivesBytes(*capture, files);
  zoomsDecodedText(*capture, files);
  binaryHasNoRow(*capture, files);
  std::println("column-preview-charset: all checks passed");
  return 0;
}
