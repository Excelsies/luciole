#include "media/media_player.h"
#include "media_clips.h"
#include "test_check.h"

#include <cstdlib>
#include <fstream>
#include <print>
#include <string>

// A Matroska file holding only a subtitle track, made with ffmpeg, prerolls with nothing to play and no decoder
// missing; the player says so. Without ffmpeg the program is skipped.
namespace {
  using luciole::AudioOutput;
  using luciole::MediaPlayer;
  using luciole::MediaState;
  using namespace test::media;

  // The exit status meson reads as a skipped test.
  constexpr int kSkipExitCode = 77;

  bool hasFfmpeg() { return std::system("ffmpeg -version >/dev/null 2>&1") == 0; }
} // namespace

int main() {
  if (!MediaPlayer::available()) {
    std::println("skipped: playback not built");
    return kSkipExitCode;
  }
  if (!hasFfmpeg()) {
    std::println("skipped: ffmpeg is not installed");
    return kSkipExitCode;
  }
  const Scratch scratch;
  Pump pump;
  std::ofstream(scratch.path("words.srt")) << "1\n00:00:00,000 --> 00:00:01,000\nhello\n";
  const std::string command = "ffmpeg -nostdin -v error -y -i '"
      + scratch.path("words.srt").string()
      + "' -c:s srt '"
      + scratch.path("words.mkv").string()
      + "'";
  TEST_CHECK(std::system(command.c_str()) == 0);
  MediaPlayer player(AudioOutput::Silent);
  TEST_CHECK(player.open(scratch.path("words.mkv").string()));
  TEST_CHECK(pump.until([&] { return player.state() == MediaState::Error; }));
  TEST_CHECK(player.error() == "This file has no playable streams.");
  std::println("media-failure-nostreams: all checks passed");
  return 0;
}
