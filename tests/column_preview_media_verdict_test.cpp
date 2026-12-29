#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "fs/gio_ptr.h"
#include "media/media_probe.h"
#include "scene_capture.h"
#include "system_data_dirs.h"
#include "temp_folder.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/palette.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/status_badge.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gio/gio.h>
#include <gst/gst.h>
#include <iterator>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

// What a media file says in the Workbench before anyone presses Play: the probe describes the file, and the registry
// says whether a decoder exists for each stream, so a file nothing can decode has its sentence and a file whose sound
// plays but whose picture cannot be decoded has its note, wrapped in a narrow pane; a file that is cut short and still
// cannot be read ends in a sentence rather than in "still reading". The clips are made with ffmpeg; without it, or on a
// machine that has the decoder these files lack, the program is skipped.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::PreviewFiles;
  using luciole::test::preview::Rig;
  namespace fs = std::filesystem;

  // The exit status meson reads as a skipped test.
  constexpr int kSkipExitCode = 77;
  constexpr std::string_view kNoDecoderNote =
      "The picture is not shown: this file uses a video format (ULY0) that this build cannot decode.";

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

  // Frames until `done` holds; fails after `limit`, naming the line of the wait.
  void until(
      Rig& rig, const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(10),
      std::source_location where = std::source_location::current()
  ) {
    const auto deadline = Clock::now() + limit;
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

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }

  void ffmpeg(const std::vector<std::string>& args) {
    std::vector<const char*> argv{"ffmpeg", "-nostdin", "-v", "error", "-y"};
    for (const auto& arg : args) {
      argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    const luciole::GioPtr<GSubprocess> process(g_subprocess_newv(
        argv.data(),
        static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr
    ));
    TEST_CHECK(process && g_subprocess_wait_check(process.get(), nullptr, nullptr));
  }

  std::string contentsOf(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), {});
  }

  // Whether the registry has a decoder for Ut Video, which no file made here may meet.
  bool hasUtVideoDecoder() {
    GstCaps* caps = gst_caps_from_string("video/x-unknown, fourcc=(string)ULY0");
    GList* all = gst_element_factory_list_get_elements(GST_ELEMENT_FACTORY_TYPE_DECODER, GST_RANK_MARGINAL);
    GList* found = gst_element_factory_list_filter(all, caps, GST_PAD_SINK, FALSE);
    const bool present = found != nullptr;
    gst_plugin_feature_list_free(found);
    gst_plugin_feature_list_free(all);
    gst_caps_unref(caps);
    return present;
  }

  bool hasFfmpeg() {
    const luciole::GString found(g_find_program_in_path("ffmpeg"));
    return found != nullptr;
  }

  MediaView* player(Rig& rig) { return dynamic_cast<MediaView*>(rig.view->content()); }

  // A video whose every stream is one nothing here decodes says so before Play, as a failure.
  void aVideoNothingDecodesSaysSoBeforePlay(Rig& rig, const fs::path& scratch) {
    ffmpeg({"-f", "lavfi", "-i", "color=c=red:s=64x64:d=0.3", "-c:v", "utvideo", (scratch / "silent.mkv").string()});
    addFile(rig, "silent.mkv", contentsOf(scratch / "silent.mkv"));
    rig.show("silent.mkv");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This file uses a video format (ULY0) that this build cannot decode.");
    TEST_CHECK(badge(rig) == "Cannot play" && rig.view->content() == nullptr);
  }

  // With a sound that plays, the file stays a player and the note about the picture shows before Play, wrapped to
  // whatever lines the pane needs at any text size.
  void aPictureNothingDecodesIsNotedBeforePlayAndWraps(Rig& rig, const fs::path& scratch) {
    ffmpeg(
        {"-f", "lavfi", "-i", "color=c=red:s=64x64:d=0.5", "-f", "lavfi", "-i", "sine=d=0.5", "-c:v", "utvideo", "-c:a",
         "pcm_s16le", (scratch / "mute.mkv").string()}
    );
    addFile(rig, "mute.mkv", contentsOf(scratch / "mute.mkv"));
    rig.show("mute.mkv");
    until(rig, [&] { return player(rig) != nullptr && player(rig)->messageLabel().text() == kNoDecoderNote; });
    TEST_CHECK(!failed(rig) && badge(rig).empty());
    for (const int percent : {100, 300}) {
      rig.preview->setPreviewSize(percent);
      constexpr int kNarrow = 266;
      for (int i = 0; i < 30; ++i) {
        (void)rig.frame(kNarrow, kHeight, 1);
      }
      const auto& note = player(rig)->messageLabel();
      TEST_CHECK(note.visible() && note.text() == kNoDecoderNote);
      // It lies inside the pane, and takes more than one line of its own text size.
      TEST_CHECK(note.x() >= 0 && note.x() + note.width() <= player(rig)->width() + 0.5F);
      TEST_CHECK(note.y() >= 0 && note.y() + note.height() <= player(rig)->height() + 0.5F);
      TEST_CHECK(note.height() > note.fontSize() * 1.9F);
    }
  }

  // A file cut short that no read can finish stays a player with Play, and says in the notes row that its details took
  // too long to read; the silent check player, which prerolls it, gives no verdict against it.
  void aCutShortFileKeepsItsPlayerAndSaysTheDetailsTookLong(Rig& rig, const fs::path& scratch) {
    ffmpeg(
        {"-f", "lavfi", "-i", "testsrc=s=160x120:d=2:r=25", "-f", "lavfi", "-i", "sine=d=2", "-c:v", "mpeg4", "-c:a",
         "aac", (scratch / "whole.mkv").string()}
    );
    auto bytes = contentsOf(scratch / "whole.mkv");
    // Keep the headers, drop every cluster, and let the file go on as zeros to a length no read finishes: the demuxer
    // has its tracks but never meets a first cluster, so no read of the details can end, whatever GStreamer exposes
    // for a stream that has no frame.
    const auto cluster = bytes.find(std::string("\x1F\x43\xB6\x75", 4));
    TEST_CHECK(cluster != std::string::npos);
    bytes.resize(cluster);
    addFile(rig, "cut.mkv", bytes);
    // Longer than the probe can read in both of its tries (kTimeLimit, then kRetryLimit) at an assumed 2 GiB/s, the
    // fastest a demuxer scans zeros, times four for a faster machine.
    constexpr std::uintmax_t kMostBytesPerSecond = std::uintmax_t{2} << 30;
    constexpr auto kProbeSeconds = std::chrono::duration_cast<std::chrono::seconds>(
        luciole::MediaFactsProbe::kTimeLimit + luciole::MediaFactsProbe::kRetryLimit
    );
    constexpr std::uintmax_t kOutlastingSize = kMostBytesPerSecond * kProbeSeconds.count() * 4;
    std::error_code error;
    fs::resize_file(rig.files.folder() / "cut.mkv", kOutlastingSize, error);
    TEST_CHECK(!error);
    rig.show("cut.mkv");
    until(
        rig,
        [&] {
          return player(rig) != nullptr
              && player(rig)->messageLabel().text() == "The details of this file took too long to read.";
        },
        std::chrono::seconds(60)
    );
    // The check player had its time to answer; nothing replaced the player and Play is there.
    until(rig, [&] { return !player(rig)->checking(); });
    TEST_CHECK(!failed(rig) && badge(rig).empty());
    TEST_CHECK(player(rig) != nullptr && player(rig)->playButton().visible());
  }
} // namespace

int main() {
  luciole::test::noSystemData(); // before GStreamer asks GLib for the user data folder
  gst_init(nullptr, nullptr);
  const bool ffmpegThere = hasFfmpeg();
  const bool utVideoCases = ffmpegThere && !hasUtVideoDecoder();
  if (!ffmpegThere) {
    std::println("skipped: no ffmpeg");
    return kSkipExitCode;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const PreviewFiles files;
  luciole::test::TempFolder scratch{"luciole-media-verdict"};
  Rig rig(*capture, files, true);
  if (utVideoCases) {
    aVideoNothingDecodesSaysSoBeforePlay(rig, scratch.path());
    aPictureNothingDecodesIsNotedBeforePlayAndWraps(rig, scratch.path());
  } else {
    std::println("skipped the Ut Video cases: a Ut Video decoder is installed");
  }
  aCutShortFileKeepsItsPlayerAndSaysTheDetailsTookLong(rig, scratch.path());
  std::println("column-preview-media-verdict: all checks passed");
  return 0;
}
