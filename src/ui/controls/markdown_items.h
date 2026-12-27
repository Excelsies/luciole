#pragma once

#include "incant/protocol.h"
#include "render/core/color.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The parts a view of Markdown is laid out in: a text, a line of code, a row of a table or a rule, each of which is
// measured and drawn apart from the others, so a long table costs no more than the rows in view. A long text and a long
// line of code are several parts, so that none of them costs more than a limit, whatever the document holds.
namespace luciole {
  // A byte of the string of one run of a text.
  struct MarkdownPlace {
    std::uint32_t run = 0;
    std::uint32_t byte = 0;
    bool operator==(const MarkdownPlace&) const = default;
  };
  struct MarkdownPart {
    MarkdownPlace from = {};
    MarkdownPlace to = {}; // not in it any more
    bool operator==(const MarkdownPart&) const = default;
  };

  struct MarkdownItem {
    enum class Kind : std::uint8_t {
      Text,
      Code,
      TableRow,
      Rule,
      Marker, // a list item or a quote with nothing in it
    };
    Kind kind = Kind::Text;
    std::uint32_t block = 0;
    std::uint32_t part = 0; // which line of the code, or row of the table
    MarkdownPart text = {}; // of a text; of a line of code its bytes, as those of run 0
    std::uint32_t line = 0; // of the source
    // The same with the share of the lines that comes before a later part of one text, which the engine does not tell:
    // it is taken from the bytes.
    double at = 0;
  };

  struct MarkdownItems {
    static constexpr std::uint32_t kNone = UINT32_MAX;

    std::vector<MarkdownItem> items;    // their places in the source never fall
    std::vector<std::uint32_t> parents; // of each block: the quote or list item around it, or kNone
    std::vector<std::uint32_t> firstOf; // the first item of each block

    // The last item that starts at or before a place in the source, a line and a share of it, and of several that
    // start there the first; the first of all when none does.
    std::size_t at(double place) const;
    // The place of the first item after this one that is not at the same, or none.
    std::optional<double> after(std::size_t item) const;
  };

  // The most of a text that is in one part: bytes shown, line breaks, and runs. The last counts as bytes because each
  // run costs its own markup and shaping.
  inline constexpr std::size_t kMarkdownTextBytes = 4000;
  inline constexpr std::size_t kMarkdownTextBreaks = 100;
  inline constexpr std::size_t kMarkdownRunCost = 20;
  // Bytes of a line of code in one part.
  inline constexpr std::size_t kMarkdownCodeBytes = 4000;
  // Characters of a picture's name, when it has no description and its address has to name it.
  inline constexpr std::size_t kMarkdownNameLength = 100;

  MarkdownItems markdownItems(const std::vector<incant::Block>& blocks);

  // The part of a text that starts at `from` and holds at most `bytes`. It ends where a line of the text does if it
  // can, else after a sentence, a word or a character.
  MarkdownPart markdownPart(const incant::MarkdownText& text, MarkdownPlace from, std::size_t bytes);
  // Where the text goes on after a part; at the end of the text, `run` is the number of its runs.
  MarkdownPlace markdownAfter(const incant::MarkdownText& text, MarkdownPlace to);

  // How long a part is, roughly and without measuring: in characters, all of it and its longest word.
  struct MarkdownLength {
    std::size_t all = 0;
    std::size_t word = 0;
  };
  MarkdownLength markdownLength(const incant::MarkdownText& text, MarkdownPart part);

  // What the links and the pictures of a document lead to.
  class MarkdownTargets {
  public:
    MarkdownTargets() = default;
    explicit MarkdownTargets(std::vector<std::string> addresses) : m_addresses(std::move(addresses)) {}

    // As it is in the document; empty for one there is none of.
    std::string_view address(std::uint32_t target) const;
    // What to open for it, if it may be opened, worked out once: a document can use one address many times.
    const std::optional<std::string>& openable(std::uint32_t target) const;

  private:
    std::vector<std::string> m_addresses;
    mutable std::unordered_map<std::uint32_t, std::optional<std::string>> m_openable;
  };

  // A text as Pango's markup, and the bytes of what it shows that are a link.
  struct MarkdownLabel {
    struct Link {
      std::size_t start = 0;
      std::size_t end = 0;
      std::string address; // one that may be opened
      int columns = 0;     // or, without an address, how far it moves a table's columns
      bool operator==(const Link&) const = default;
    };
    std::string markup;
    std::vector<Link> links; // in order
    std::size_t bytes = 0;   // shown
  };

  struct MarkdownInks {
    Color link;
    Color quiet;
    Color codeBehind;
  };

  // A part of a text. An image is its description in words, or the name of its file: nothing is ever loaded for it.
  // With `apart` every word is on a line of its own, for measuring the widest one.
  MarkdownLabel markdownLabel(
      const incant::MarkdownText& text, const MarkdownTargets& targets, MarkdownPart part, const MarkdownInks& inks,
      bool apart = false
  );
  // Puts quiet words, or words that are a link, after what a label shows.
  void addWords(MarkdownLabel& label, std::string_view words, const Color& color);
  void addLink(MarkdownLabel& label, std::string_view words, MarkdownLabel::Link link, const Color& color);
} // namespace luciole
