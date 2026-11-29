#include "media/media_player.h"
#include "media/missing_plugin.h"
#include "media_clips.h"
#include "test_check.h"

#include <cstdint>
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

  // An IVF file of one AV1 frame, whose bytes no decoder is asked to read here.
  std::string ivfWithAv1() {
    std::string out = "DKIF"
        + std::string("\x00\x00\x20\x00", 4)
        + "AV01"
        + std::string("\x10\x00\x10\x00", 4)
        + le32(30)
        + le32(1)
        + le32(1)
        + le32(0);
    out += le32(16) + le32(0) + le32(0) + std::string(16, '\x0A');
    return out;
  }

  // Whether this machine has a software AV1 decoder, in which case a file of AV1 frames is not one nobody can decode.
  // Decoders that run on a graphics device are kept out of a preview's choice.
  bool hasAv1Decoder() {
    GstCaps* caps = gst_caps_from_string("video/x-av1");
    GList* all = gst_element_factory_list_get_elements(GST_ELEMENT_FACTORY_TYPE_DECODER, GST_RANK_MARGINAL);
    GList* found = gst_element_factory_list_filter(all, caps, GST_PAD_SINK, FALSE);
    bool present = false;
    // At most as many steps as the list has factories.
    for (const GList* item = found; item != nullptr; item = item->next) {
      const char* klass = gst_element_factory_get_klass(GST_ELEMENT_FACTORY(item->data));
      present = present || klass == nullptr || !std::string_view(klass).contains("Hardware");
    }
    gst_plugin_feature_list_free(found);
    gst_plugin_feature_list_free(all);
    gst_caps_unref(caps);
    return present;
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
    // A video-only file with no decoder for its stream ends the preroll without an error of its own.
    write(scratch.path("av1.ivf"), ivfWithAv1());
    if (hasAv1Decoder()) {
      std::println("skipped the AV1 file: this machine has an AV1 decoder");
    } else {
      TEST_CHECK(
          failureOf(pump, scratch.path("av1.ivf")) == "The AV1 decoder is not installed, so this file cannot be played."
      );
    }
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
