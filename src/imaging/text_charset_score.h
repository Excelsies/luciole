#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  // The plausibility of a reading is a whole number from 0 to this.
  inline constexpr int kMaxPlausibility = 20;
  // Only this many leading characters of a text are scored.
  inline constexpr std::size_t kScoredCharacters = 4096;

  // How much `utf8` reads as text in some language, from 0 (gibberish) to kMaxPlausibility, judged from GLib's Unicode
  // tables alone: the share of its non-ASCII characters that sit well, a Latin letter beyond Latin-1 counting three
  // quarters. A character sits badly when it is
  //  - a letter in a word that mixes scripts (Latin letters beside Han, kana or Hangul are no mix where those are a
  //    quarter of the letters), switches case inside the word at a non-ASCII letter (a lower-case letter followed by an
  //    upper-case one), is three letters or more that are all accented Latin, or follows a combining mark that starts
  //    the word;
  //  - a letter in a text with ten or more accented Latin letters that are over half of its Latin letters;
  //  - one of three or more non-ASCII characters in a row, with no space, that hold Latin letters and signs and no
  //    other script's letters;
  //  - a symbol or number sign touching a letter, or punctuation or a dash between two letters; but a degree after a
  //    digit, a cent, pound, not, minus, parallel or fullwidth tilde sign beside Han or kana, a
  //    multiplication sign between two letters or digits, a superscript digit after a digit or a letter or two, a trade
  //    mark, registered or copyright sign ending a word, a middle dot between Latin letters, a maqaf between Hebrew
  //    letters and punctuation beside Han characters are ordinary;
  //  - a box drawing, block or shape character, a half-width katakana in a text with no other Japanese in it, or a
  //    private use, unassigned, surrogate or control code point.
  // Han, Hiragana, Katakana and Bopomofo count as one script. Only the first kScoredCharacters characters are
  // scored, so the work is linear in a bounded size. Text with no non-ASCII character scores the maximum.
  int textPlausibility(std::string_view utf8);

  // A distinct reading of some bytes: the encoding named for it and how plausible its text is. `detected`: the
  // detector's guess is this encoding or one that reads the same text.
  struct ScoredReading {
    std::string name;
    int plausibility;
    bool detected;
  };

  // The readings to list, by name: those scoring at least three quarters of the best, no more than
  // kMaxCharsetCandidates. The detector's reading, when it is among them, comes first, however it compares with the
  // best; the others follow by score, equal scores in the order given.
  std::vector<std::string> selectCandidates(std::vector<ScoredReading> readings);
} // namespace luciole
