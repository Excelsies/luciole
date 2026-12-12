#pragma once

#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "fs/file_metadata.h"
#include "fs/gio_ptr.h"
#include "fs/location.h"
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
#include <cstdint>
#include <functional>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <print>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// What the content look tests share: files added to the fixture folder of a rig and waited for, the wait for a result
// with the state it stopped in, and the parts of the view the checks read.
namespace luciole::test::look {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  inline std::string text(const std::vector<std::uint8_t>& bytes) { return {bytes.begin(), bytes.end()}; }

  // A real JPEG made by the picture library.
  inline std::string jpeg() {
    gchar* buffer = nullptr;
    gsize length = 0;
    const luciole::GioPtr<GdkPixbuf> rgb(gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, 64, 48));
    gdk_pixbuf_fill(rgb.get(), 0x3080c0ffU);
    TEST_CHECK(gdk_pixbuf_save_to_buffer(rgb.get(), &buffer, &length, "jpeg", nullptr, "quality", "90", nullptr));
    std::string bytes(buffer, length);
    g_free(buffer);
    return bytes;
  }

  inline void waitForRow(Rig& rig, std::string_view name) {
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  // The type the listing gives the file.
  inline std::string typeOf(const Rig& rig, std::string_view name) {
    const auto& model = rig.browser.model();
    for (const auto id : model.rows()) {
      if (model.entry(id)->name == name) {
        return std::string(model.entry(id)->contentType.value_or(""));
      }
    }
    TEST_CHECK(false);
    return {};
  }

  // The listing has the file and has read the contents of every file whose name does not decide its type, so the
  // entry a preview is given has the type the real listing gives it, as it has in a window.
  inline void noticed(Rig& rig, std::string_view name) {
    waitForRow(rig, name);
    // The row can show before the pass that reads the contents has begun: the flag alone may still be clear, so the
    // type must also be there.
    const auto sniffed = [&] {
      return !rig.browser.model().snapshot().contentTypesPending && !typeOf(rig, name).empty();
    };
    for (int round = 0; round < 4000 && !sniffed(); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(sniffed());
  }

  inline void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    noticed(rig, name);
  }

  inline void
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

  inline const AnimatedImageView* picture(const Rig& rig) {
    return dynamic_cast<const AnimatedImageView*>(rig.view->content());
  }

  // The sentence for a file the system types `type` that holds `actual` ("a PDF document"). The system's own name for
  // the type is not spelled out: it is whatever this machine's type database says.
  inline std::string namedNote(std::string_view type, std::string_view actual) {
    return "This file is named as "
        + luciole::fileTypeDescription(luciole::FileType::Regular, false, luciole::InternedText(type))
        + " but holds "
        + std::string(actual)
        + ".";
  }

  inline std::string note(const Rig& rig) { return std::string(rig.view->noteLabel().text()); }

  inline bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  inline std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  // What the preview of the file shows.
  inline std::string_view shows(const Rig& rig) {
    if (rig.preview->load() == nullptr) {
      return rig.preview->overlaid() ? "card" : "nothing";
    }
    if (failed(rig)) {
      return "failed";
    }
    const auto* content = rig.view->content();
    if (dynamic_cast<const luciole::TableView*>(content) != nullptr) {
      return "table";
    }
    if (dynamic_cast<const TextTileView*>(content) != nullptr) {
      return "text";
    }
    if (picture(rig) != nullptr) {
      return "picture";
    }
    if (dynamic_cast<const luciole::PdfPagesView*>(content) != nullptr) {
      return "pages";
    }
    if (dynamic_cast<const MediaView*>(content) != nullptr) {
      return "player";
    }
    if (dynamic_cast<const MeshView*>(content) != nullptr) {
      return "model";
    }
    return rig.preview->load()->status() == luciole::ColumnPreviewStatus::Still ? "card" : "other";
  }

  inline bool settled(const Rig& rig) {
    return rig.preview->load() == nullptr
        ? rig.preview->overlaid()
        : (rig.preview->load()->status() != luciole::ColumnPreviewStatus::Loading
           && (rig.shown() || failed(rig) || rig.preview->load()->status() == luciole::ColumnPreviewStatus::Still));
  }

  struct Case {
    std::string name;
    std::string bytes;
    std::string type; // the type the listing gives the file
    std::string shows;
    std::string note;
  };

  inline void check(Rig& rig, const Case& row) {
    addFile(rig, row.name, row.bytes);
    if (typeOf(rig, row.name) != row.type) {
      std::println(stderr, "{} has type {}, not {}", row.name, typeOf(rig, row.name), row.type);
    }
    TEST_CHECK(typeOf(rig, row.name) == row.type);
    rig.show(row.name);
    until(rig, [&] { return settled(rig); });
    // The note appears with the switch, so the settled state is the final one.
    if (shows(rig) != row.shows || note(rig) != row.note) {
      std::println(
          stderr, "{} (type {}) shows {} with note '{}', not {} with note '{}'", row.name, typeOf(rig, row.name),
          shows(rig), note(rig), row.shows, row.note
      );
    }
    TEST_CHECK(shows(rig) == row.shows);
    TEST_CHECK(note(rig) == row.note);
    TEST_CHECK(rig.view->noteLabel().visible() == !row.note.empty());
  }

  // The main of a look test: the helper calls its workers are started by, then `checks` over one rig of the fixture
  // folder, with playback where this build has it.
  inline int run(int argc, char** argv, std::string_view name, void (*checks)(Rig&)) {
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
    checks(rig);
    std::println("{}: all checks passed", name);
    return 0;
  }
} // namespace luciole::test::look
