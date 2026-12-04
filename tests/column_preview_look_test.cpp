#include "animation_files.h"
#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "fs/gio_ptr.h"
#include "media/media_player.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/sheet_preview.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/controls/mesh_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/pdf_pages_view.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <iterator>
#include <print>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A file whose name says one format and whose bytes are another: when the loader of the name cannot read it, the
// preview takes one look at the first bytes and shows the file through the loader of the format they name, with a
// sentence that says what happened.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;
  using namespace std::string_literals;
  namespace pdf = luciole::test::pdf;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  std::string text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

  // A real JPEG made by the picture library.
  std::string jpeg() {
    gchar* buffer = nullptr;
    gsize length = 0;
    const luciole::GioPtr<GdkPixbuf> rgb(gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 64, 48));
    gdk_pixbuf_fill(rgb.get(), 0x3080c0ffU);
    TEST_CHECK(gdk_pixbuf_save_to_buffer(rgb.get(), &buffer, &length, "jpeg", nullptr, "quality", "90", nullptr));
    std::string bytes(buffer, length);
    g_free(buffer);
    return bytes;
  }

  void waitForRow(Rig& rig, std::string_view name) {
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    waitForRow(rig, name);
  }

  void
  until(Rig& rig, const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      const auto* load = rig.preview->load();
      std::println(
          stderr, "no result for the wait at line {}: status {} message '{}' badge '{}' note '{}' facts '{}'",
          where.line(), load != nullptr ? static_cast<int>(load->status()) : -1, rig.view->message(),
          rig.view->statusBadge().label->text(), rig.view->noteLabel().text(), rig.view->factsLabel().text()
      );
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  const AnimatedImageView* picture(const Rig& rig) {
    return dynamic_cast<const AnimatedImageView*>(rig.view->content());
  }

  std::string note(const Rig& rig) { return std::string(rig.view->noteLabel().text()); }

  // The content is a PDF's pages with the note, when the name said video.
  void pdfUnderAVideoName(Rig& rig) {
    addFile(rig, "clip.mp4", pdf::plain(2));
    rig.show("clip.mp4");
    if (!luciole::MediaPlayer::available()) {
      // Without a player the name is not a loader: the page's own preview stays and no note is made.
      until(rig, [&] { return rig.preview->load() == nullptr; });
      TEST_CHECK(!rig.view->noteLabel().visible());
      return;
    }
    until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::PdfPagesView*>(rig.view->content()); });
    TEST_CHECK(rig.view->noteLabel().visible());
    TEST_CHECK(note(rig) == "This file is named as MPEG-4 video but holds a PDF document.");
    TEST_CHECK(rig.view->message().empty());
    TEST_CHECK(rig.view->factsLabel().text().contains("2 pages"));
  }

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  // A file of a name no loader knows holds a format one does: the bytes decide, once.
  void hexIsNotShownForAKnownFormat(Rig& rig) {
    addFile(rig, "report.bin", jpeg());
    rig.show("report.bin");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(note(rig) == "This file holds a JPEG picture, which its name does not say.");
    TEST_CHECK(badge(rig).empty() && rig.view->factsLabel().text().contains("64 × 48"));
    // A named format that the bytes do not hold, as a text file: the bytes are PNG.
    addFile(rig, "words.txt", text(::test::stillPng(12, 8, {1, 2, 3, 255})));
    rig.show("words.txt");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(note(rig) == "This file is named as Plain text document but holds a PNG picture.");
    TEST_CHECK(!rig.preview->load()->showsText() && !rig.preview->load()->showsTable());
  }

  // A document in a ZIP without its extension is read as a document, and never offered for editing.
  void zipBasedDocumentsWithoutTheirExtension(Rig& rig) {
    luciole::test::table::writeZip(rig.files.folder() / "letter.bin", luciole::test::preview::letterMembers());
    std::ifstream in(rig.files.folder() / "letter.bin", std::ios::binary);
    addFile(rig, "letter.bin", std::string(std::istreambuf_iterator<char>(in), {}));
    rig.show("letter.bin");
    until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()); });
    TEST_CHECK(note(rig) == "This file holds a Word document, which its name does not say.");
    TEST_CHECK(!rig.preview->load()->showsText() && !rig.preview->load()->showsTable());
    TEST_CHECK(rig.view->factsLabel().text().contains("KiB"));
  }

  // Text under any other name is shown as text, as a file named .bin that holds text always was.
  void textUnderAPictureName(Rig& rig) {
    addFile(rig, "notes.png", "just some words\nand more\n");
    rig.show("notes.png");
    until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()); });
    TEST_CHECK(note(rig) == "This file is named as PNG image but holds text.");
    TEST_CHECK(rig.preview->load()->showsText());
    addFile(rig, "plain.bin", "words in a file named bin\n");
    rig.show("plain.bin");
    until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()); });
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.preview->load()->showsText());
  }

  // Private key material stays refused whatever the file is named.
  void aPrivateKeyStaysRefused(Rig& rig) {
    addFile(
        rig, "key.png",
        "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAABG5vbmU=\n-----END OPENSSH PRIVATE KEY-----\n"
    );
    rig.show("key.png");
    until(rig, [&] { return rig.shown() && !badge(rig).empty(); });
    TEST_CHECK(badge(rig) == "Private key");
    TEST_CHECK(rig.preview->load()->showsText()); // the refusal's words, as for any text file
  }

  // Bytes of no known format, and a damaged file of the format its name says, keep the sentences they had.
  void whatIsNotRecognizedKeepsItsSentence(Rig& rig) {
    addFile(rig, "clip.mp4.png", luciole::test::preview::binaryBytes());
    rig.show("clip.mp4.png");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This picture is damaged or uses a variant this build does not decode.");
    TEST_CHECK(badge(rig) == "Read error" && !rig.view->noteLabel().visible());
    addFile(rig, "broken.png", "\x89PNG\r\n\x1a\n not a picture"s);
    rig.show("broken.png");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This picture is damaged or uses a variant this build does not decode.");
    TEST_CHECK(!rig.view->noteLabel().visible());
  }

  // A damaged document of the family its name says is no mismatch, though the system's type names another member of
  // the family: a Word template that cannot be read is not "named as a Word template but a Word document".
  void aDamagedDocumentOfItsOwnFamily(Rig& rig) {
    luciole::test::table::writeZip(
        rig.files.folder() / "broken.dotx", {{"[Content_Types].xml", "<Types/>"}, {"word/styles.xml", "<styles/>"}}
    );
    std::ifstream in(rig.files.folder() / "broken.dotx", std::ios::binary);
    addFile(rig, "broken.dotx", std::string(std::istreambuf_iterator<char>(in), {}));
    rig.show("broken.dotx");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible());
  }

  // A model that cannot be read says so; its source is not shown in its place.
  void aModelThatFailsStaysAModel(Rig& rig) {
    addFile(rig, "broken.stl", "just some words that are no model\n");
    rig.show("broken.stl");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->content() == nullptr);
    TEST_CHECK(!rig.view->message().empty());
  }

  // Sound under a picture name, and archives and workbooks under no name, go to their own loaders; a sound needs the
  // player.
  void otherFormatsUnderPictureNames(Rig& rig) {
    addFile(rig, "tone.png", luciole::test::preview::wavBytes(1600));
    rig.show("tone.png");
    if (luciole::MediaPlayer::available()) {
      until(rig, [&] { return rig.shown() && note(rig).contains("holds a WAV sound file"); });
      TEST_CHECK(note(rig) == "This file is named as PNG image but holds a WAV sound file.");
      TEST_CHECK(dynamic_cast<const MediaView*>(rig.view->content()) != nullptr);
    } else {
      until(rig, [&] { return failed(rig); });
      TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->content() == nullptr);
    }
    luciole::test::table::writeZip(
        rig.files.folder() / "pack.bin", {{"docs/readme.txt", "hello archive\n"}, {"src/main.cpp", "int main() {}\n"}}
    );
    std::ifstream zip(rig.files.folder() / "pack.bin", std::ios::binary);
    addFile(rig, "pack.bin", std::string(std::istreambuf_iterator<char>(zip), {}));
    rig.show("pack.bin");
    until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::TableView*>(rig.view->content()); });
    TEST_CHECK(note(rig) == "This file holds a ZIP archive, which its name does not say.");
    TEST_CHECK(rig.view->factsLabel().text().contains("2 entries"));
    luciole::test::table::writeZip(
        rig.files.folder() / "book.bin",
        luciole::test::table::xlsxMembers(
            {{"Budget", "<row r=\"1\">" + luciole::test::table::textCell("A1", "x") + "</row>"}}
        )
    );
    std::ifstream book(rig.files.folder() / "book.bin", std::ios::binary);
    addFile(rig, "book.bin", std::string(std::istreambuf_iterator<char>(book), {}));
    rig.show("book.bin");
    until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::TableView*>(rig.view->content()); });
    TEST_CHECK(note(rig) == "This file holds an Excel workbook, which its name does not say.");
    TEST_CHECK(!rig.preview->load()->showsTable() && !rig.preview->load()->showsText());
  }

  // A sound that plays under another sound name is left alone; so is a link whose target's name is wrong.
  void aSoundThatPlaysIsLeftAlone(Rig& rig) {
    if (!luciole::MediaPlayer::available()) {
      return;
    }
    addFile(rig, "tune.mp3", luciole::test::preview::wavBytes(1600));
    rig.show("tune.mp3");
    until(rig, [&] { return rig.shown() && dynamic_cast<const MediaView*>(rig.view->content()) != nullptr; });
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->message().empty());
  }

  // A model with a reader is shown as one, whatever its name says.
  void aModelUnderAPictureName(Rig& rig) {
    addFile(
        rig, "scene.png",
        "ply\nformat ascii 1.0\nelement vertex 4\nproperty float x\nproperty float y\nproperty float z\n"
        "element face 4\nproperty list uchar int vertex_indices\nend_header\n"
        "0 0 0\n1 0 0\n0 1 0\n0 0 1\n3 0 1 2\n3 0 1 3\n3 0 2 3\n3 1 2 3\n"
    );
    rig.show("scene.png");
    until(rig, [&] { return rig.shown() && dynamic_cast<const MeshView*>(rig.view->content()) != nullptr; });
    TEST_CHECK(note(rig) == "This file is named as PNG image but holds a PLY model.");
    TEST_CHECK(rig.view->factsLabel().text().contains("4 triangles"));
  }

  // A font is left to the page's own preview, with the note: no load stays and the card has the font's type.
  void aFontUnderAPictureName(Rig& rig) {
    addFile(rig, "face.bmp", "\0\x01\0\0\0\x0A\0\x80\0\x03\0\x20 and nothing of a font after"s);
    rig.show("face.bmp");
    until(rig, [&] { return rig.preview->load() == nullptr && rig.preview->overlaid(); });
    TEST_CHECK(note(rig) == "This file is named as Windows BMP image but holds a TrueType font.");
    TEST_CHECK(rig.preview->cardEntry() && rig.preview->cardEntry()->contentType.value_or("") == "font/ttf");
    TEST_CHECK(rig.preview->cardEntry()->name == "face.bmp");
  }

  // A link is shown as its target, so its target takes the same look.
  void aLinkTakesTheLookOfItsTarget(Rig& rig) {
    if (!luciole::MediaPlayer::available()) {
      return;
    }
    std::filesystem::create_symlink(rig.files.folder() / "clip.mp4", rig.files.folder() / "alias.mp4");
    waitForRow(rig, "alias.mp4");
    rig.show("alias.mp4");
    until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::PdfPagesView*>(rig.view->content()); });
    TEST_CHECK(note(rig) == "This file is named as MPEG-4 video but holds a PDF document.");
  }

  // A damaged PNG under a name the previews know but cannot show is a picture that could not be read.
  void aDamagedPictureUnderAnotherName(Rig& rig) {
    addFile(rig, "x.fits", "\x89PNG\r\n\x1a\n not a picture"s);
    rig.show("x.fits");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(note(rig).ends_with("but holds a PNG picture."));
    TEST_CHECK(rig.view->message() == "This picture is damaged or uses a variant this build does not decode.");
  }

  // A loader that reads the file is never second-guessed: these are shown as they are, with no note.
  void filesThatReadAreLeftAlone(Rig& rig) {
    addFile(rig, "photo.png", jpeg());
    rig.show("photo.png");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->message().empty());
    addFile(rig, "snapshot.jpg", text(::test::stillWebp(40, 30, {200, 60, 60, 255}, false)));
    rig.show("snapshot.jpg");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->message().empty());
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--document-preview-worker") {
    return luciole::runDocumentPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--mesh-preview-worker") {
    return luciole::runMeshPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--sheet-preview-worker") {
    return luciole::runSheetPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2; // never run the checks again from a helper call this test does not serve
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  Rig rig(*capture, files, luciole::MediaPlayer::available());
  filesThatReadAreLeftAlone(rig);
  pdfUnderAVideoName(rig);
  hexIsNotShownForAKnownFormat(rig);
  zipBasedDocumentsWithoutTheirExtension(rig);
  textUnderAPictureName(rig);
  aPrivateKeyStaysRefused(rig);
  whatIsNotRecognizedKeepsItsSentence(rig);
  otherFormatsUnderPictureNames(rig);
  aSoundThatPlaysIsLeftAlone(rig);
  aModelUnderAPictureName(rig);
  aFontUnderAPictureName(rig);
  aLinkTakesTheLookOfItsTarget(rig);
  aDamagedDocumentOfItsOwnFamily(rig);
  aModelThatFailsStaysAModel(rig);
  aDamagedPictureUnderAnotherName(rig);
  std::println("column-preview-look: all checks passed");
  return 0;
}
