#pragma once

#include "incant/protocol.h"
#include "render/core/color.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The parts a view of Markdown is laid out in: a text, a line of code, a row of a table or a rule, each of which is
// measured and drawn apart from the others, so a long table costs no more than the rows in view.
namespace luciole {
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
    std::uint32_t from = 0; // bytes [from, to) of the strings of a text, which is long for one item otherwise
    std::uint32_t to = 0;
    std::uint32_t line = 0; // of the source
  };

  struct MarkdownItems {
    static constexpr std::uint32_t kNone = UINT32_MAX;

    std::vector<MarkdownItem> items;    // their lines never fall
    std::vector<std::uint32_t> parents; // of each block: the quote or list item around it, or kNone
    std::vector<std::uint32_t> firstOf; // the first item of each block

    // The last item that starts at or before a line; the first when none does.
    std::size_t at(std::uint32_t line) const;
  };

  // At most this many bytes and line breaks of a text are in one item.
  inline constexpr std::size_t kMarkdownTextBytes = 4000;
  inline constexpr std::size_t kMarkdownTextBreaks = 100;

  MarkdownItems markdownItems(const std::vector<incant::Block>& blocks);

  // A text as Pango's markup, and the bytes of what it shows that are a link.
  struct MarkdownLabel {
    struct Link {
      std::size_t start = 0;
      std::size_t end = 0;
      std::string address; // one that may be opened
      bool operator==(const Link&) const = default;
    };
    std::string markup;
    std::vector<Link> links;
  };

  struct MarkdownInks {
    Color link;
    Color quiet;
    Color codeBehind;
  };

  // Bytes [from, to) of the text's strings. An image is its description in words: nothing is ever loaded for it.
  MarkdownLabel markdownLabel(
      const incant::MarkdownText& text, const std::vector<std::string>& targets, std::size_t from, std::size_t to,
      const MarkdownInks& inks
  );
  std::size_t markdownBytes(const incant::MarkdownText& text);
} // namespace luciole
