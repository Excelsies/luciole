#include "media/media_player.h"
#include "media/missing_plugin.h"
#include "media_clips.h"
#include "test_check.h"

#include <cstdint>
#include <fstream>
#include <print>
#include <string>

// What the player says when a file cannot be played, and how a missing decoder is named.
namespace {
  using luciole::AudioOutput;
  using luciole::MediaPlayer;
  using luciole::MediaState;
  using namespace test::media;

  GstStructure* missing(const char* type, const char* caps, const char* name) {
    GstCaps* parsed = gst_caps_from_string(caps);
    GstStructure* structure =
        gst_structure_new("missing-plugin", "type", G_TYPE_STRING, type, "detail", GST_TYPE_CAPS, parsed, nullptr);
    if (name != nullptr) {
      gst_structure_set(structure, "name", G_TYPE_STRING, name, nullptr);
    }
    gst_caps_unref(parsed);
    return structure;
  }

  std::string sentence(const char* type, const char* caps, const char* name) {
    GstStructure* structure = missing(type, caps, name);
    const auto text = luciole::media::missingPluginSentence(*structure);
    gst_structure_free(structure);
    return text.value_or("");
  }

  void decodersAreNamed() {
    TEST_CHECK(
        sentence("decoder", "video/x-av1", "AV1 decoder")
        == "The AV1 decoder is not installed, so this file cannot be played."
    );
    TEST_CHECK(
        sentence("decoder", "audio/x-caf", "Apple Core Audio Format demuxer")
        == "The Apple Core Audio Format demuxer is not installed, so this file cannot be played."
    );
    // A codec GStreamer can only call by its media type is described by its kind and its code.
    TEST_CHECK(
        sentence("decoder", "video/x-unknown, fourcc=(string)ULY0", "video/x-unknown decoder")
        == "This file uses a video format (ULY0) that this build cannot decode."
    );
    TEST_CHECK(
        sentence("decoder", "audio/x-unknown, codec-id=(string)A_REAL/28_8", nullptr)
        == "This file uses an audio format (A_REAL/28_8) that this build cannot decode."
    );
    TEST_CHECK(
        sentence("decoder", "video/x-unknown-fourcc, fourcc=(uint)1248030828", "video/x-unknown-fourcc decoder")
        == "This file uses a format that this build cannot decode."
    );
    TEST_CHECK(
        sentence("decoder", "video/x-unknown", nullptr)
        == "This file uses a video format that this build cannot decode."
    );
    TEST_CHECK(
        sentence("decoder", "text/plain", "text/plain decoder") == "This file is not in a format this build can play."
    );
    // Encoders and other messages say nothing.
    TEST_CHECK(sentence("encoder", "video/x-av1", "AV1 encoder").empty());
    GstStructure* other = gst_structure_new_empty("state-changed");
    TEST_CHECK(!luciole::media::missingPluginSentence(*other));
    gst_structure_free(other);
  }

  void write(const fs::path& path, const std::string& bytes) { std::ofstream(path, std::ios::binary) << bytes; }

  std::string wavWithFormat(std::uint16_t tag) {
    const auto u32 = [](std::uint32_t value) {
      return std::string{
          static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU),
          static_cast<char>((value >> 16U) & 0xFFU), static_cast<char>((value >> 24U) & 0xFFU)
      };
    };
    const auto u16 = [](std::uint16_t value) {
      return std::string{static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU)};
    };
    return "RIFF"
        + u32(36 + 1600)
        + "WAVEfmt "
        + u32(16)
        + u16(tag)
        + u16(1)
        + u32(8000)
        + u32(16000)
        + u16(2)
        + u16(16)
        + "data"
        + u32(1600)
        + std::string(1600, '\0');
  }

  // The words the player gives a file it cannot play, once it has tried.
  std::string failureOf(Pump& pump, const fs::path& path) {
    MediaPlayer player(AudioOutput::Silent);
    TEST_CHECK(player.open(path.string()));
    TEST_CHECK(pump.until([&] { return player.state() == MediaState::Error; }));
    return player.error();
  }

  void filesThatCannotBePlayedSayWhy(Pump& pump, const Scratch& scratch) {
    write(scratch.path("empty.mp3"), "");
    write(scratch.path("garbage.mp4"), std::string(800, 'x'));
    write(scratch.path("odd.wav"), wavWithFormat(0x7FFF));
    for (const char* name : {"empty.mp3", "garbage.mp4", "odd.wav"}) {
      const auto words = failureOf(pump, scratch.path(name));
      std::println("{}: {}", name, words);
      TEST_CHECK(!words.empty() && words.size() < 200 && !words.contains('\n'));
    }
  }
} // namespace

int main() {
  const Scratch scratch;
  Pump pump;
  decodersAreNamed();
  filesThatCannotBePlayedSayWhy(pump, scratch);
  std::println("media-failure-words: all checks passed");
  return 0;
}
