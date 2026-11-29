#include "media/error_words.h"
#include "media/media_player.h"
#include "media/missing_plugin.h"
#include "media_clips.h"
#include "test_check.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <print>
#include <string>
#include <string_view>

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

  std::string le32(std::uint32_t value) {
    return std::string{
        static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU),
        static_cast<char>((value >> 16U) & 0xFFU), static_cast<char>((value >> 24U) & 0xFFU)
    };
  }

  std::string riffChunk(const std::string& tag, const std::string& data) {
    return tag
        + le32(static_cast<std::uint32_t>(data.size()))
        + data
        + (data.size() % 2 != 0 ? std::string(1, '\0') : "");
  }

  std::string riffList(const std::string& kind, const std::string& data) {
    return "LIST" + le32(static_cast<std::uint32_t>(4 + data.size())) + kind + data;
  }

  // An AVI of two 16 x 16 frames of a video codec, "ULY0", that no decoder installed here knows.
  std::string aviWithUnknownCodec() {
    const std::string header = [&] {
      std::string out;
      for (const std::uint32_t value : {100000U, 0U, 0U, 0x10U, 2U, 0U, 1U, 0U, 16U, 16U, 0U, 0U, 0U, 0U}) {
        out += le32(value);
      }
      return out;
    }();
    std::string stream = "vidsULY0";
    for (const std::uint32_t value : {0U, 0U, 0U, 1U, 10U, 0U, 2U, 64U, 0xFFFFFFFFU, 0U, 0U, 0x00100010U}) {
      stream += le32(value);
    }
    std::string format = le32(40) + le32(16) + le32(16) + std::string("\x01\x00\x18\x00", 4) + "ULY0" + le32(768);
    format += std::string(16, '\0');
    const std::string frame(64, '\0');
    const std::string movi = riffList("movi", riffChunk("00dc", frame) + riffChunk("00dc", frame));
    const std::string body = "AVI "
        + riffList("hdrl",
                   riffChunk("avih", header) + riffList("strl", riffChunk("strh", stream) + riffChunk("strf", format)))
        + movi;
    return "RIFF" + le32(static_cast<std::uint32_t>(body.size())) + body;
  }

  // An AVI with a "ULY0" video stream no decoder knows, and 8 kHz PCM sound that plays.
  std::string aviWithSound() {
    std::string stream = "audsPCM ";
    for (const std::uint32_t value : {0U, 0U, 0U, 2U, 16000U, 0U, 1U, 1600U, 0xFFFFFFFFU, 2U, 0U, 0U}) {
      stream += le32(value);
    }
    const std::string format =
        std::string("\x01\x00\x01\x00", 4) + le32(8000) + le32(16000) + std::string("\x02\x00\x10\x00\x00\x00", 6);
    std::string header;
    for (const std::uint32_t value : {100000U, 0U, 0U, 0x10U, 1U, 0U, 2U, 0U, 16U, 16U, 0U, 0U, 0U, 0U}) {
      header += le32(value);
    }
    std::string video = "vidsULY0";
    for (const std::uint32_t value : {0U, 0U, 0U, 1U, 10U, 0U, 1U, 64U, 0xFFFFFFFFU, 0U, 0U, 0x00100010U}) {
      video += le32(value);
    }
    const std::string videoFormat = le32(40)
        + le32(16)
        + le32(16)
        + std::string("\x01\x00\x18\x00", 4)
        + "ULY0"
        + le32(768)
        + std::string(16, '\0');
    const std::string movi =
        riffList("movi", riffChunk("00dc", std::string(64, '\0')) + riffChunk("01wb", std::string(1600, '\0')));
    const std::string body = "AVI "
        + riffList("hdrl",
                   riffChunk("avih", header)
                       + riffList("strl", riffChunk("strh", video) + riffChunk("strf", videoFormat))
                       + riffList("strl", riffChunk("strh", stream) + riffChunk("strf", format)))
        + movi;
    return "RIFF" + le32(static_cast<std::uint32_t>(body.size())) + body;
  }

  // A Matroska file that ends after its header: no stream in it can be played.
  std::string matroskaWithNoStreams() {
    return std::string(
        "\x1A\x45\xDF\xA3\x9F\x42\x86\x81\x01\x42\xF7\x81\x01\x42\xF2\x81\x04\x42\xF3\x81\x08\x42\x82\x88matroska"
        "\x42\x87\x81\x04\x42\x85\x81\x02\x18\x53\x80\x67\x01\xFF\xFF\xFF\xFF\xFF\xFF\xFF",
        64
    );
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
    write(scratch.path("unknown.avi"), aviWithUnknownCodec());
    TEST_CHECK(
        failureOf(pump, scratch.path("unknown.avi")) == "This file uses a video format that this build cannot decode."
    );
    for (const char* name : {"empty.mp3", "garbage.mp4", "odd.wav"}) {
      const auto words = failureOf(pump, scratch.path(name));
      std::println("{}: {}", name, words);
      TEST_CHECK(!words.empty() && words.size() < 200 && !words.contains('\n'));
      // Never GStreamer's own text.
      for (const char* raw :
           {"Stream contains no data", "This appears to be a text file", "Could not determine type",
            "Internal data stream error", "Could not decode stream", "invalid and cannot be played"}) {
        TEST_CHECK(!words.contains(raw));
      }
    }
    // A container with nothing in it says it is damaged or has nothing to play.
    write(scratch.path("empty.mkv"), matroskaWithNoStreams());
    TEST_CHECK(
        failureOf(pump, scratch.path("empty.mkv")) == "This file is damaged, or none of its streams can be played."
    );
    // A picture with no decoder while the sound plays: the player is not in error and says what is missing.
    write(scratch.path("sound.avi"), aviWithSound());
    MediaPlayer player(AudioOutput::Silent);
    TEST_CHECK(player.open(scratch.path("sound.avi").string()));
    TEST_CHECK(pump.until([&] { return player.state() != MediaState::Loading; }));
    TEST_CHECK(player.state() == MediaState::Paused && !player.hasVideo());
    TEST_CHECK(
        player.missingPicture()
        == "The picture is not shown: this file uses a video format that this build cannot decode."
    );
  }
} // namespace

// What a refused access, a settings error and a write error say: a source that is not authorized is a file the user
// may not read unless it is the application's own refusal of a network source, and an element that fails on a setting
// or a write is not known to be the output.
void resourceErrorsSayWhatIsKnown() {
  const auto words = [](gint code, const char* message) {
    GError* error = g_error_new_literal(GST_RESOURCE_ERROR, code, message);
    auto text = luciole::media::playbackErrorWords(error, nullptr);
    g_error_free(error);
    return text;
  };
  TEST_CHECK(
      words(GST_RESOURCE_ERROR_NOT_AUTHORIZED, "Permission denied")
      == "This file could not be opened: you do not have permission to read it."
  );
  TEST_CHECK(
      words(GST_RESOURCE_ERROR_NOT_AUTHORIZED, "Only local files are played.") == "Only local files are played."
  );
  TEST_CHECK(words(GST_RESOURCE_ERROR_SETTINGS, "bad setting") == "The file cannot be played.");
  TEST_CHECK(words(GST_RESOURCE_ERROR_WRITE, "write failed") == "The file cannot be played.");
  TEST_CHECK(words(GST_RESOURCE_ERROR_OPEN_WRITE, "no device") == "The sound or video output could not be used.");
}

// A Matroska file holding only a subtitle track prerolls with nothing to play and no decoder missing.
void aFileWithNoStreamToPlaySaysSo(Pump& pump, const Scratch& scratch) {
  write(scratch.path("words.srt"), "1\n00:00:00,000 --> 00:00:01,000\nhello\n");
  const std::string command = "ffmpeg -nostdin -v error -y -i '"
      + scratch.path("words.srt").string()
      + "' -c:s srt '"
      + scratch.path("words.mkv").string()
      + "'";
  TEST_CHECK(std::system(command.c_str()) == 0);
  TEST_CHECK(failureOf(pump, scratch.path("words.mkv")) == "This file has no playable streams.");
}

int main() {
  const Scratch scratch;
  Pump pump;
  decodersAreNamed();
  resourceErrorsSayWhatIsKnown();
  filesThatCannotBePlayedSayWhy(pump, scratch);
  aFileWithNoStreamToPlaySaysSo(pump, scratch);
  std::println("media-failure-words: all checks passed");
  return 0;
}
