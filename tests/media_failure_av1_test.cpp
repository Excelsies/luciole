#include "media/media_player.h"
#include "media_clips.h"
#include "test_check.h"

#include <fstream>
#include <print>
#include <string>
#include <string_view>

// A video-only file whose stream has no decoder installed says which decoder it needs. A machine with a software AV1
// decoder cannot show this, and the test says so by skipping.
namespace {
  using luciole::AudioOutput;
  using luciole::MediaPlayer;
  using luciole::MediaState;
  using namespace test::media;

  std::string le32(std::uint32_t value) {
    return std::string{
        static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU),
        static_cast<char>((value >> 16U) & 0xFFU), static_cast<char>((value >> 24U) & 0xFFU)
    };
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

} // namespace

int main() {
  const Scratch scratch;
  Pump pump;
  if (hasAv1Decoder()) {
    std::println("skipped: this machine has an AV1 decoder");
    return ::test::kSkipExitCode;
  }
  const auto path = scratch.path("av1.ivf");
  std::ofstream(path, std::ios::binary) << ivfWithAv1();
  MediaPlayer player(AudioOutput::Silent);
  TEST_CHECK(player.open(path.string()));
  TEST_CHECK(pump.until([&] { return player.state() == MediaState::Error; }));
  TEST_CHECK(player.error() == "The AV1 decoder is not installed, so this file cannot be played.");
  std::println("media-failure-av1: all checks passed");
  return 0;
}
