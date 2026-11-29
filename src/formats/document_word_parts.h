#pragma once

#include "formats/document_text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// The parts of a Word document besides its body: the styles that name headings and lists, and the numbering that
// says how a list is marked.
namespace luciole::formats::word {
  // The outline level that says body text, and the heading level (1 to 6) of an outline level from 0 to 8.
  inline constexpr int kBodyOutline = 9;
  inline std::uint8_t outlineHeading(int outline) {
    return outline == kBodyOutline ? std::uint8_t{0} : static_cast<std::uint8_t>(std::min(outline + 1, 6));
  }

  // What a paragraph style says of its paragraphs: a heading level from 1 to 6 (0 for body text), and the list it
  // puts them in (an empty `numId` for none) at `level`.
  struct ParagraphStyle {
    std::uint8_t heading = 0;
    std::string numId;
    std::size_t level = 0;
  };

  // word/styles.xml: each style's name, parent, outline level and list. A style names a heading by its outline
  // level, or else by its name ("heading 1" to "heading 9", "Title", "Subtitle"); an unknown style id is read as
  // such a name.
  class Styles {
  public:
    static std::expected<Styles, DocumentError> read(std::string_view xml, const DocumentLimits& limits);

    // The style with this id and the styles it is based on, nearest first, for at most kMaxBasedOn steps.
    ParagraphStyle resolve(std::string_view styleId) const;
    // Styles past DocumentLimits::maxStyles were left out.
    bool capped() const noexcept { return m_capped; }

  private:
    struct Info {
      std::string name;
      std::string basedOn;
      int outline = -1; // 0 to 8, 9 for body text, -1 when the style does not say
      std::string numId;
      int level = -1;
    };

    std::map<std::string, Info, std::less<>> m_styles;
    bool m_capped = false;
  };

  // word/numbering.xml: the marker of each list level, and the count of each list's items. Items are counted per
  // abstract list, so lists that share one continue its count, unless a list restarts a level with `startOverride`.
  // Level formats other than a bullet, none, decimal, letters and roman numerals are numbered in decimal, and a
  // `lvlOverride` that defines a level of its own is not followed.
  class Numbering {
  public:
    static constexpr std::size_t kLevels = 9;

    static std::expected<Numbering, DocumentError> read(std::string_view xml, const DocumentLimits& limits);

    // The marker of the next item of list `numId` at `level`: "•" for a bullet, "4." for a number, empty for a level
    // with no marker. Nothing for a list the numbering does not define. Counts the item: an item resets the counts
    // of the deeper levels.
    std::optional<std::string> nextMarker(std::string_view numId, std::size_t level);
    bool capped() const noexcept { return m_capped; }

  private:
    enum class Kind : std::uint8_t { Bullet, Number, None };

    struct Level {
      Kind kind = Kind::Bullet; // a level the numbering does not define is a bullet
      NumberFormat format = NumberFormat::Decimal;
      std::int64_t start = 1;
    };

    struct Abstract {
      std::array<Level, kLevels> levels{};
      std::array<std::int64_t, kLevels> counts{}; // the last number shown at each level; -1 before the first
      Abstract() { counts.fill(-1); }
    };

    struct List {
      std::string abstractId;
      std::array<std::optional<std::int64_t>, kLevels> restart{}; // startOverride of each level, until used
    };

    std::map<std::string, Abstract, std::less<>> m_abstracts;
    std::map<std::string, List, std::less<>> m_lists;
    bool m_capped = false;
  };
} // namespace luciole::formats::word
