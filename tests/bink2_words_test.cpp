#include "media/bink2_words.h"
#include "test_check.h"

#include <print>
#include <string>

namespace {
  using luciole::media::bink2::refusal;
  using luciole::media::bink2::words;

  void wholeRefusalsGiveTheirSentence() {
    TEST_CHECK(words(refusal("media.bink2-stream.not-bink2")) == "This is not a Bink 2 video.");
    const auto sized =
        refusal("media.bink2-stream.video-size", {{"width", "9000"}, {"height", "5000"}, {"side", "4096"}});
    TEST_CHECK(words(sized) == "The video is 9000 by 5000 pixels; at most 4096 are played.");
    // Text that is no refusal comes back as it is.
    TEST_CHECK(words("thumbnail request cancelled") == "thumbnail request cancelled");
    // A separator inside a value cannot shift the pairs after it.
    TEST_CHECK(
        words(refusal("media.bink2-stream.threads", {{"reason", "a|b"}}))
        == "The decoder's threads could not be started: a/b."
    );
  }

  // A refusal cut inside a name or a value, or with too many pairs, still gives a sentence: the pairs that are whole
  // fill it and the others stay visible as {name}.
  void brokenRefusalsGiveWhatTheyCan() {
    const std::string sized = refusal("media.bink2-stream.video-size", {{"width", "9000"}, {"height", "5000"}});
    TEST_CHECK(
        words(sized.substr(0, sized.size() - 5)) == "The video is 9000 by {height} pixels; at most {side} are played."
    );
    TEST_CHECK(
        words("media.bink2-stream.video-size|width|9000|hei")
        == "The video is 9000 by {height} pixels; at most {side} are played."
    );
    TEST_CHECK(
        words("media.bink2-stream.video-size|width")
        == "The video is {width} by {height} pixels; at most {side} are played."
    );
    TEST_CHECK(words("media.bink2-stream.not-bink2|extra|a|more|b|and|c|too|d") == "This is not a Bink 2 video.");
  }
} // namespace

int main() {
  wholeRefusalsGiveTheirSentence();
  brokenRefusalsGiveWhatTheyCan();
  std::println("bink2-words: all checks passed");
  return 0;
}
