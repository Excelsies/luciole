#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// Characters that nobody can see. None of them is passed over in silence, as a text may hold a name that only looks
// like another one, or a sentence that is for a program and not for the reader.
//
// Unseen are control characters, the characters that Unicode lists to be ignored where they are not supported
// (Default_Ignorable_Code_Point) and those that only steer how the text around them is written. Some belong where they
// stand and are no more than how a character is written:
//   the joiners between two letters of a script whose letters join or combine, such as Arabic or Hindi;
//   a joiner after a letter of Malayalam or Bengali without its vowel, which writes the form it has at a word's end;
//   a joiner between two emoji, and the tags that make the flag of a region;
//   one selector after a character that has several forms: an emoji, a sign for a key, a letter of Chinese or
//   Mongolian; the fillers that stand for a missing part in a syllable of Hangul.
// The signs that Arabic, Syriac and Kaithi write around or over digits are seen, although Unicode counts them among
// those that steer.
namespace luciole::editing {
  struct Drawn {
    std::string text;    // to draw instead
    bool stands = false; // `text` stands for what cannot be drawn itself
    bool hides = false;  // unseen characters are with those of `text`, which a line at its end is to tell
  };

  // How the character in the bytes [begin, end) of `text` is drawn; nothing when it is drawn as it is. `text` is valid
  // UTF-8, and what is around the character in it tells whether something belongs there, and so does `next`, in which
  // the line goes on after `text`. One of which nothing at all is seen has something that stands for it.
  std::optional<Drawn>
  drawnOtherwise(std::string_view text, std::size_t begin, std::size_t end, std::string_view next = {});

  // The end of the flag of a region, such as Scotland, that starts at `at`; `at` itself when there is none.
  std::size_t flagEnd(std::string_view text, std::size_t at);
} // namespace luciole::editing
