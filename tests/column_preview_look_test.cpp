#include "animation_files.h"
#include "column_preview_fixture.h"
#include "column_preview_look_support.h"
#include "column_preview_rig.h"
#include "fs/archive_container_types.h"
#include "media/media_player.h"
#include "test_check.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/mesh_preview.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/controls/mesh_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/pdf_pages_view.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <string_view>
#include <vector>

// A file whose name says one format and whose bytes are another: when the loader of the name cannot read it, the
// preview takes one look at the first bytes and shows the file through the loader of the format they name, with a
// sentence that says what happened.
namespace {
  using namespace luciole::test::look;
  using namespace std::string_literals;
  namespace pdf = luciole::test::pdf;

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
    TEST_CHECK(note(rig) == namedNote("video/mp4", "a PDF document"));
    TEST_CHECK(rig.view->message().empty());
    TEST_CHECK(rig.view->factsLabel().text().contains("2 pages"));
  }

  // A file of a name no loader knows holds a format one does: the listing types it by its bytes as it does in a window,
  // so the picture it names is shown without a note. A named format that the bytes do not hold is a mismatch.
  void hexIsNotShownForAKnownFormat(Rig& rig) {
    addFile(rig, "report.bin", jpeg());
    TEST_CHECK(typeOf(rig, "report.bin") == "image/jpeg");
    rig.show("report.bin");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(!rig.view->noteLabel().visible());
    TEST_CHECK(badge(rig).empty() && rig.view->factsLabel().text().contains("64 × 48"));
    addFile(rig, "words.txt", text(::test::stillPng(12, 8, {1, 2, 3, 255})));
    rig.show("words.txt");
    until(rig, [&] { return rig.shown() && picture(rig) != nullptr; });
    TEST_CHECK(note(rig) == namedNote("text/plain", "a PNG picture"));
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
    TEST_CHECK(note(rig) == namedNote("image/png", "text"));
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
      TEST_CHECK(note(rig) == namedNote("image/png", "a WAV sound file"));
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
    TEST_CHECK(!rig.view->noteLabel().visible());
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
    TEST_CHECK(note(rig) == namedNote("image/png", "a PLY model"));
    TEST_CHECK(rig.view->factsLabel().text().contains("4 triangles"));
  }

  // A font is left to the page's own preview, with the note: no load stays and the card has the font's type.
  void aFontUnderAPictureName(Rig& rig) {
    addFile(rig, "face.bmp", "\0\x01\0\0\0\x0A\0\x80\0\x03\0\x20 and nothing of a font after"s);
    rig.show("face.bmp");
    until(rig, [&] { return rig.preview->load() == nullptr && rig.preview->overlaid(); });
    TEST_CHECK(note(rig) == namedNote("image/bmp", "a TrueType font"));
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
    TEST_CHECK(note(rig) == namedNote("video/mp4", "a PDF document"));
  }

  // A damaged PNG under the name of a format the application reads itself is a picture that could not be read.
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

  // A format that fails under its own name is no mismatch when the system spells its type another way than the
  // signatures do: a HEIC picture is image/heif, an animated PNG image/apng, and the name of a PLY says its reader.
  // No second load starts and no note is made.
  void theSameFormatUnderAnotherTypeName(Rig& rig) {
    addFile(
        rig, "photo.heic",
        "\0\0\0\x18"
        "ftypheic\0\0\0\0"s
            + std::string(64, '\0')
    );
    TEST_CHECK(typeOf(rig, "photo.heic") == "image/heif");
    rig.show("photo.heic");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible());
    addFile(rig, "broken.apng", "\x89PNG\r\n\x1a\n not a picture"s);
    TEST_CHECK(typeOf(rig, "broken.apng") == "image/apng");
    rig.show("broken.apng");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible());
    addFile(rig, "cut.ply", "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\n");
    rig.show("cut.ply");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible());
  }

  // A photo of a raw format that is an ISO base media file under a brand no video has is a picture that could not be
  // shown, not an MP4 video.
  void aRawPhotoIsNotAVideo(Rig& rig) {
    addFile(
        rig, "IMG_0001.cr3",
        "\0\0\0\x18"
        "ftypcrx \0\0\0\0"s
            + std::string(64, '\0')
    );
    rig.show("IMG_0001.cr3");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible() && !rig.view->message().empty());
  }

  // The Archive-Like Files switch decides for a container name, and the look does not decide again: a ZIP under a
  // container name that the switch left off is never listed, whatever type the file had when it was followed.
  void aContainerNameKeepsItsSwitch(Rig& rig) {
    luciole::test::table::writeZip(
        rig.files.folder() / "made.zip.tmp", {{"docs/readme.txt", "hello\n"}, {"src/main.cpp", "int main() {}\n"}}
    );
    std::ifstream in(rig.files.folder() / "made.zip.tmp", std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(in), {});
    std::filesystem::remove(rig.files.folder() / "made.zip.tmp");
    for (const auto* name : {"app.xapk", "pkg.whl"}) {
      addFile(rig, name, bytes);
      TEST_CHECK(typeOf(rig, name) == "application/zip");
      rig.preview->setOpenAsArchive({});
      rig.show(name);
      // The listing types it ZIP, which no loader of a container name reads when the switch is off: the page's card.
      until(rig, [&] { return rig.preview->load() == nullptr && rig.preview->overlaid(); });
      TEST_CHECK(
          !rig.view->noteLabel().visible() && dynamic_cast<const luciole::TableView*>(rig.view->content()) == nullptr
      );
      // Before the listing has read the contents the type is unknown and the bytes are shown raw.
      rig.show(name, "application/octet-stream");
      until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()); });
      TEST_CHECK(
          !rig.view->noteLabel().visible() && dynamic_cast<const luciole::TableView*>(rig.view->content()) == nullptr
      );
      TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
      // Switched on, the container is listed without a note.
      luciole::ArchiveContainerSet all;
      all.set();
      rig.preview->setOpenAsArchive(all);
      rig.show(name);
      until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::TableView*>(rig.view->content()); });
      TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->factsLabel().text().contains("2 entries"));
    }
    rig.preview->setOpenAsArchive({});
  }

  // The thumbnail service keeps a request for a file as one type apart from a request as another: the look asks
  // again, as the picture it found, for a file whose first load, the poster of a video, may have failed, and a failure
  // of the first must not be the answer to the second.
  void theServiceKeepsTheTypesOfAFileApart(Rig& rig) {
    addFile(
        rig, "diagram.mp4",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"30\"><rect width=\"40\" height=\"30\" "
        "fill=\"#0a78c8\"/></svg>"
    );
    const auto& model = rig.browser.model();
    std::optional<luciole::DirectoryEntry> video;
    for (const auto id : model.rows()) {
      if (model.entry(id)->name == "diagram.mp4") {
        video = *model.entry(id);
      }
    }
    TEST_CHECK(video && video->contentType.value_or("") == "video/mp4");
    const auto asVideo = rig.thumbnails.request(*video, 256, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(asVideo != nullptr);
    until(rig, [&] { return asVideo->ready; });
    auto svg = *video;
    svg.contentType = luciole::InternedText("image/svg+xml");
    const auto asPicture = rig.thumbnails.request(svg, 256, true, luciole::ThumbnailPurpose::Preview);
    TEST_CHECK(asPicture != nullptr && asPicture != asVideo);
    until(rig, [&] { return asPicture->ready; });
    TEST_CHECK(asPicture->pixels != nullptr);
  }

  // A file whose first bytes cannot be read for the look keeps the sentence its own load gave, and no note is made.
  void aFileTheLookCannotReadKeepsItsSentence(Rig& rig) {
    addFile(rig, "locked.png", "\x89PNG\r\n\x1a\n not a picture"s);
    std::filesystem::permissions(rig.files.folder() / "locked.png", std::filesystem::perms::none);
    rig.show("locked.png");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(!rig.view->noteLabel().visible() && !rig.view->message().empty());
    std::filesystem::permissions(rig.files.folder() / "locked.png", std::filesystem::perms::owner_all);
  }
} // namespace

int main(int argc, char** argv) {
  return luciole::test::look::run(argc, argv, "column-preview-look", [](Rig& rig) {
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
    theSameFormatUnderAnotherTypeName(rig);
    aRawPhotoIsNotAVideo(rig);
    aContainerNameKeepsItsSwitch(rig);
    theServiceKeepsTheTypesOfAFileApart(rig);
    aFileTheLookCannotReadKeepsItsSentence(rig);
  });
}
