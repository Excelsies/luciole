#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "media/media_player.h"
#include "scene_capture.h"
#include "slow_pdf_tools.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/pdf_pages_view.h"
#include "ui/workbench/status_badge.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Files the preview cannot show in a form of their own say so in a sentence and a badge; text with no known name is
// shown as text; an empty file of a picture or media name is Empty.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  // Frames until `done` holds; fails after 10 seconds.
  void
  until(Rig& rig, const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      std::println(stderr, "no result for the wait at line {}", where.line());
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  constexpr std::string_view kMiffSentence =
      "This is an ImageMagick picture, which needs ImageMagick and a working Bubblewrap installed to show.";

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  // A sentence and a badge in place of the content, at the size the control gives.
  void formatsKnownByNameSayWhat(Rig& rig) {
    addFile(
        rig, "scene.fbx",
        "Kaydara FBX Binary  \0"
        "not read"
    );
    rig.show("scene.fbx");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This is an FBX model, which this build cannot show.");
    TEST_CHECK(badge(rig) == "Unsupported" && rig.view->content() == nullptr);
    const float base = rig.view->messageLabel().fontSize();
    rig.preview->setPreviewSize(200);
    until(rig, [&] { return rig.view->messageLabel().fontSize() > base * 1.9F; });
    TEST_NEAR(rig.view->messageLabel().fontSize(), base * 2, 0.01F);
    rig.preview->setPreviewSize(100);
    const luciole::test::preview::PathScope none("/nonexistent");
    addFile(rig, "image.miff", "id=ImageMagick  version=1.0\n");
    rig.show("image.miff");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == kMiffSentence);
  }

  // A name alone does not make a format: ordinary text under it is text, and its own bytes say the notice.
  void namesNeedTheirBytes(Rig& rig) {
    const luciole::test::preview::PathScope none("/nonexistent");
    const std::string words = "just some words, nothing more\n";
    for (const std::string_view name :
         {"backup.off", "tune.abc", "plain.miff", "s.step", "w.wrl", "x.x3d", "d.dae", "u.usda", "a.amf", "c.fbx",
          "e.blend"}) {
      addFile(rig, name, words);
      rig.show(name);
      until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr; });
      TEST_CHECK(badge(rig).empty() && rig.view->message().empty());
    }
    // Text that starts like a signature but is not one.
    const std::string igesLike = std::string(72, ' ') + "S 12345 and more words\n";
    const std::pair<std::string_view, std::string_view> lookalikes[] = {
        {"notes.off", "OFFICE hours are posted on the door\n"},
        {"quote.off", "OFF the record, said the man\n"},
        {"short.off", "OFF\n3 1\n"},
        {"words.miff", "id=Image is the name of a field in such a file\n"},
        {"lines.igs", igesLike},
    };
    for (const auto& [name, bytes] : lookalikes) {
      addFile(rig, name, bytes);
      rig.show(name);
      until(rig, [&] { return rig.shown() && dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr; });
      TEST_CHECK(badge(rig).empty() && rig.view->message().empty());
    }
    const std::pair<std::string_view, std::string_view> real[] = {
        {"r2.off", "COFF 3 1 0\n"},
        {"r3.off", "OFF\n# a comment\n\n3 1 0\n"},
        {"r4.off", "4OFF\n4\n3 1 0\n"},
        {"r.miff", "id=ImageMagick  version=1.0\n"},
        {"r.igs", "                                                                        S      1\n"},
        {"r0.igs", "                                                                        S0000001\n"},
        {"r.off", "OFF\n3 1 0\n"},
        {"r.wrl", "#VRML V2.0 utf8\n"},
        {"r.x3d", "<?xml version=\"1.0\"?><X3D>"},
        {"r.dae", "<?xml version=\"1.0\"?><COLLADA>"},
        {"r.usda", "#usda 1.0\n"},
        {"r.step", "ISO-10303-21;\nHEADER;\n"},
        {"r.amf", "<?xml version=\"1.0\"?><amf>"},
        {"r.blend", "BLENDER-v300"},
        {"rz.blend", std::string_view("\x28\xB5\x2F\xFD\x24\x40\x01\x00", 8)},
        {"rg.blend", std::string_view("\x1F\x8B\x08\x00\x00\x00\x00\x00", 8)},
    };
    for (const auto& [name, bytes] : real) {
      addFile(rig, name, bytes);
      rig.show(name);
      until(rig, [&] { return failed(rig); });
      TEST_CHECK(badge(rig) == "Unsupported" && rig.view->message().starts_with("This is a"));
      TEST_CHECK(rig.view->message().contains("which"));
    }
  }

  // A load that cannot start the preview the file had before says so, with no exception out of the read's callback.
  void aFallbackThatCannotStartIsSaid(Rig& rig) {
    const luciole::test::preview::PathScope none("/nonexistent");
    addFile(rig, "words.miff", "just some words\n");
    luciole::ColumnPreviewRequest request;
    for (const auto id : rig.browser.model().rows()) {
      if (rig.browser.model().entry(id)->name == "words.miff") {
        request.entry = *rig.browser.model().entry(id);
      }
    }
    TEST_CHECK(request.entry.name == "words.miff");
    request.kind = luciole::ColumnPreviewKind::Notice;
    request.fallback = luciole::ColumnPreviewKind::Text;
    luciole::ColumnPreviewView view;
    // No text service: the fallback preview cannot be made.
    const auto load = luciole::startColumnPreviewLoad(
        view, request, luciole::WorkbenchPreviewWorkers{.text = nullptr, .thumbnails = &rig.thumbnails}, [] {}
    );
    TEST_CHECK(load != nullptr);
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (load->status() != luciole::ColumnPreviewStatus::Failed && Clock::now() < deadline) {
      Rig::pump();
      load->update();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(load->status() == luciole::ColumnPreviewStatus::Failed);
    TEST_CHECK(view.message() == "This file could not be previewed.");
  }

  // The load of a picture the decoder refuses, for the file `name` with the system type `type` forced on its entry.
  std::string refusedPictureSentence(Rig& rig, std::string_view name, std::string_view type) {
    luciole::ColumnPreviewRequest request;
    for (const auto id : rig.browser.model().rows()) {
      if (rig.browser.model().entry(id)->name == name) {
        request.entry = *rig.browser.model().entry(id);
      }
    }
    TEST_CHECK(request.entry.name == name);
    request.entry.contentType = std::string(type);
    request.kind = luciole::ColumnPreviewKind::Picture;
    luciole::ColumnPreviewView view;
    const auto load = luciole::startColumnPreviewLoad(
        view, request, luciole::WorkbenchPreviewWorkers{.text = &rig.text, .thumbnails = &rig.thumbnails}, [] {}
    );
    TEST_CHECK(load != nullptr);
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (load->status() != luciole::ColumnPreviewStatus::Failed && Clock::now() < deadline) {
      Rig::pump();
      load->update();
      rig.thumbnails.endFrame();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(load->status() == luciole::ColumnPreviewStatus::Failed);
    return view.message();
  }

  // A picture the loader refuses says the notice of the format its name says when that format has no signature, or
  // the bytes carry it: the system sniffs an AV1 stream of Open Bitstream Units as a Targa picture. Bytes that
  // refused the ImageMagick signature keep the loader's own sentence.
  void aPictureThatFailsKeepsTheNoticeOfItsName(Rig& rig) {
    const luciole::test::preview::PathScope none("/nonexistent");
    addFile(
        rig, "stream.obu",
        std::string(
            "\x12\x00\x0A\x0A\x00\x00\x00\x03\xB4\xFF\x73\x6B\xE4\x01\x32\xD3\x0A\x14\x00\x21\xD0\x30\x20\x85"
            "\x1C\x40\x15\xD0\xDD\x6D\x5A\x8F\x01\x1F\xA4\x95\xFA\xCB\xC4\x7D",
            40
        )
    );
    TEST_CHECK(
        refusedPictureSentence(rig, "stream.obu", "image/x-tga")
        == "This is an AV1 video stream, which this build cannot play."
    );
    addFile(rig, "damaged.miff", std::string("\x89PNG\r\n\x1A\n", 8) + std::string(120, '\x07'));
    TEST_CHECK(
        refusedPictureSentence(rig, "damaged.miff", "image/png")
        == "This picture is damaged or uses a variant this build does not decode."
    );
    addFile(rig, "real.miff", "id=ImageMagick  version=1.0\n" + std::string(120, ' '));
    TEST_CHECK(refusedPictureSentence(rig, "real.miff", "image/png") == kMiffSentence);
  }

  // A zip-based format lists its entries when Archive-Like Files switches it on, else it says what it is.
  void zipBasedFormatsFollowTheArchiveSwitch(Rig& rig) {
    const std::vector<luciole::test::table::ZipMember> members{{"model/3dmodel.model", "<model/>"}};
    luciole::ArchiveContainerSet on;
    on.set();
    rig.preview->setOpenAsArchive(on);
    luciole::test::table::writeZip(rig.files.folder() / "on.3mf", members);
    addFile(rig, "on.3mf", "");
    luciole::test::table::writeZip(rig.files.folder() / "on.3mf", members);
    rig.show("on.3mf");
    until(rig, [&] { return rig.shown() && dynamic_cast<const luciole::TableView*>(rig.view->content()) != nullptr; });
    rig.preview->setOpenAsArchive({});
    luciole::test::table::writeZip(rig.files.folder() / "off.3mf", members);
    addFile(rig, "off.3mf", "");
    luciole::test::table::writeZip(rig.files.folder() / "off.3mf", members);
    rig.show("off.3mf");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This is a 3MF model, which this build cannot show.");
  }

  // An AVI of two 16 x 16 red frames, which ffmpeg reads whatever the file is called.
  std::string redAvi() {
    const auto le = [](std::uint32_t v) {
      return std::string{
          static_cast<char>(v & 255U), static_cast<char>((v >> 8U) & 255U), static_cast<char>((v >> 16U) & 255U),
          static_cast<char>((v >> 24U) & 255U)
      };
    };
    const auto chunk = [&](const std::string& tag, const std::string& data) {
      return tag
          + le(static_cast<std::uint32_t>(data.size()))
          + data
          + (data.size() % 2 != 0 ? std::string(1, '\0') : "");
    };
    const auto list = [&](const std::string& kind, const std::string& data) {
      return "LIST" + le(static_cast<std::uint32_t>(4 + data.size())) + kind + data;
    };
    std::string header;
    for (const std::uint32_t v : {100000U, 0U, 0U, 0x10U, 2U, 0U, 1U, 0U, 16U, 16U, 0U, 0U, 0U, 0U}) {
      header += le(v);
    }
    std::string stream = "vidsDIB ";
    for (const std::uint32_t v : {0U, 0U, 0U, 1U, 10U, 0U, 2U, 768U, 0xFFFFFFFFU, 0U, 0U, 0x00100010U}) {
      stream += le(v);
    }
    const std::string format =
        le(40) + le(16) + le(16) + std::string("\x01\x00\x18\x00", 4) + le(0) + le(768) + std::string(16, '\0');
    std::string frame;
    for (int i = 0; i < 256; ++i) {
      frame += std::string("\x28\x28\xC8", 3);
    }
    const std::string body = "AVI "
        + list("hdrl", chunk("avih", header) + list("strl", chunk("strh", stream) + chunk("strf", format)))
        + list("movi", chunk("00db", frame) + chunk("00db", frame));
    return "RIFF" + le(static_cast<std::uint32_t>(body.size())) + body;
  }

  // The file is left to the page's own preview: no load, no content, no sentence, no badge.
  void expectPageOwnPreview(Rig& rig) {
    until(rig, [&] { return rig.preview->load() == nullptr && rig.preview->overlaid(); });
    TEST_CHECK(rig.view->content() == nullptr && rig.view->message().empty() && badge(rig).empty());
  }

  // A video the system does not call video, played by its name, still has its poster before Play.
  void namedVideoHasAPoster(Rig& rig) {
    addFile(rig, "clip.mxf", redAvi());
    rig.show("clip.mxf");
    if (!luciole::MediaPlayer::available()) {
      expectPageOwnPreview(rig);
      return;
    }
    until(rig, [&] {
      const auto* player = dynamic_cast<const MediaView*>(rig.view->content());
      return player != nullptr && player->showsPoster();
    });
  }

  // Which sentence follows a `.ai` file depends on its first bytes.
  void illustratorAndPostScript(Rig& rig) {
    addFile(rig, "art.ai", luciole::test::pdf::plain(1));
    addFile(rig, "page.ps", "%!PS-Adobe-3.0\n%%EOF\n");
    addFile(rig, "page.eps", "%!PS-Adobe-3.0 EPSF-3.0\n");
    for (const std::string_view name : {"page.ps", "page.eps"}) {
      rig.show(name);
      until(rig, [&] { return failed(rig); });
      TEST_CHECK(rig.view->message() == "This is a PostScript document, which this build cannot show.");
    }
    rig.show("art.ai"); // a PDF by its bytes: its pages are shown
    until(rig, [&] {
      return rig.shown() && dynamic_cast<const luciole::PdfPagesView*>(rig.view->content()) != nullptr;
    });
  }

  void playlistsAreText(Rig& rig) {
    addFile(rig, "list.m3u", "#EXTM3U\nsong-one.mp3\nsong-two.mp3\n");
    rig.show("list.m3u");
    until(rig, [&] { return rig.shown(); });
    TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(dynamic_cast<const MediaView*>(rig.view->content()) == nullptr);
  }

  void textWithNoKnownNameIsText(Rig& rig) {
    addFile(rig, "level.tscn", "[gd_scene format=3]\n\n[node name=\"Root\" type=\"Node2D\"]\n");
    rig.show("level.tscn");
    until(rig, [&] { return rig.shown(); });
    TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(rig.view->factsLabel().text().contains("3 lines"));
    // The same name over bytes that are not text goes back to the page's own preview: no hex, no sentence.
    addFile(
        rig, "binary.tscn",
        std::string(
            "\x7F"
            "ELF\0\x01\x02\x03",
            8
        )
    );
    rig.show("binary.tscn");
    until(rig, [&] { return rig.preview->load() == nullptr && rig.preview->overlaid(); });
    TEST_CHECK(rig.view->content() == nullptr && rig.view->message().empty() && badge(rig).empty());
  }

  void wideTextNamesItsEncoding(Rig& rig) {
    addFile(rig, "wide.txt", std::string("\xFF\xFEh\0i\0\n\0", 8));
    rig.show("wide.txt");
    until(rig, [&] { return rig.shown(); });
    TEST_CHECK(rig.view->factsLabel().text().contains("UTF-16 LE"));
    TEST_CHECK(dynamic_cast<const TextTileView*>(rig.view->content()) != nullptr);
  }

  void emptyFilesAreEmpty(Rig& rig) {
    for (const std::string_view name : {"empty.png", "empty.mp4", "empty.mp3"}) {
      addFile(rig, name, "");
      rig.show(name);
      until(rig, [&] { return rig.shown(); });
      TEST_CHECK(badge(rig) == "Empty");
      TEST_CHECK(dynamic_cast<const MediaView*>(rig.view->content()) == nullptr);
    }
  }

  // A sound or video file the player cannot open says why, in the player's words, before anyone presses Play; one it
  // can open stays a player.
  void unplayableMediaSaysWhy(Rig& rig) {
    std::string garbage;
    for (int i = 0; i < 600; ++i) {
      garbage += static_cast<char>((i * 7 + 129) % 256);
    }
    addFile(rig, "garbage.mp4", garbage);
    // A WAV file whose format no decoder reads.
    addFile(
        rig, "odd.wav",
        std::string(
            "RIFF\x34\x00\x00\x00WAVEfmt \x10\x00\x00\x00\xFF\x7F\x01\x00\x40\x1F\x00\x00\x80\x3E\x00\x00"
            "\x02\x00\x10\x00"
            "data\x10\x00\x00\x00",
            44
        ) + std::string(16, '\0')
    );
    if (!luciole::MediaPlayer::available()) {
      // Without playback a sound or video file is a still: the page's own preview shows it, with no sentence.
      for (const std::string_view name : {"garbage.mp4", "odd.wav", "tone.wav"}) {
        rig.show(name);
        expectPageOwnPreview(rig);
      }
      return;
    }
    for (const std::string_view name : {"garbage.mp4", "odd.wav"}) {
      rig.show(name);
      until(rig, [&] { return failed(rig); });
      const auto& words = rig.view->message();
      std::println("{}: {}", name, words);
      TEST_CHECK(words.size() > 10 && words.ends_with('.') && badge(rig) == "Cannot play");
      TEST_CHECK(rig.view->content() == nullptr);
    }
    rig.show("tone.wav");
    until(rig, [&] { return rig.shown(); });
    // A file whose details the probe read in full is not opened a second time.
    bool checked = false;
    for (int i = 0; i < 100; ++i) {
      (void)rig.frame(kWidth, kHeight, 1);
      const auto* player = dynamic_cast<const MediaView*>(rig.view->content());
      checked = checked || (player != nullptr && player->checking());
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    TEST_CHECK(!checked);
    TEST_CHECK(dynamic_cast<const MediaView*>(rig.view->content()) != nullptr && !failed(rig));
    TEST_CHECK(rig.view->message().empty() && badge(rig).empty());
  }

  // A PDF whose first read runs out of time says so, with its own badge.
  void aPdfThatTakesTooLongToReadSaysSo(Rig& rig) {
    addFile(rig, "slow.pdf", luciole::test::pdf::plain(2));
    {
      const luciole::test::SlowPdfTools slow({"pdfinfo"}, 300);
      rig.show("slow.pdf");
      until(rig, [&] { return failed(rig); });
    }
    TEST_CHECK(rig.view->message() == "This PDF took too long to read.");
    TEST_CHECK(badge(rig) == "Too slow" && rig.view->content() == nullptr);
  }
} // namespace

int main(int argc, char** argv) {
  // The decoder helper is this program started with the worker flag.
  if (argc > 1 && std::string_view(argv[1]) == "--thumbnail-worker") {
    std::vector<std::string_view> args(argv + 2, argv + argc);
    return luciole::runThumbnailWorker(args);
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
  formatsKnownByNameSayWhat(rig);
  namesNeedTheirBytes(rig);
  aFallbackThatCannotStartIsSaid(rig);
  aPictureThatFailsKeepsTheNoticeOfItsName(rig);
  zipBasedFormatsFollowTheArchiveSwitch(rig);
  namedVideoHasAPoster(rig);
  illustratorAndPostScript(rig);
  playlistsAreText(rig);
  textWithNoKnownNameIsText(rig);
  wideTextNamesItsEncoding(rig);
  emptyFilesAreEmpty(rig);
  unplayableMediaSaysWhy(rig);
  aPdfThatTakesTooLongToReadSaysSo(rig);
  std::println("column-preview-notice: all checks passed");
  return 0;
}
