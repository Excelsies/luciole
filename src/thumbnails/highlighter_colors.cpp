#include "thumbnails/highlighter_colors.h"

#include <array>
#include <stdexcept>

namespace luciole {
  namespace {
    using formats::StyleRole;

    // The palette color each slot draws (the side pane's table) and the role that has that color: 0 on-surface
    // variant, 1 error, 2 tertiary, 3 secondary, 4 and 5 primary, 6 tertiary, 7 on-surface.
    constexpr std::array<StyleRole, 8> kSlotRoles{
        StyleRole::Comment, StyleRole::Removal, StyleRole::String,    StyleRole::Number,
        StyleRole::Keyword, StyleRole::Keyword, StyleRole::Attribute, StyleRole::Plain,
    };
  } // namespace

  StyleRole highlighterRole(unsigned slot) {
    if (slot >= kSlotRoles.size()) {
      throw std::out_of_range("a highlighter color slot is 0 through 7");
    }
    return kSlotRoles[slot];
  }

  std::optional<unsigned> highlighterSlot(StyleRole role) {
    switch (role) {
    case StyleRole::Keyword:
    case StyleRole::Key:
    case StyleRole::DiffHeader:
    case StyleRole::Heading:
      return 4;
    case StyleRole::Number:
    case StyleRole::Literal:
    case StyleRole::Tag:
    case StyleRole::Hunk:
    case StyleRole::Link:
      return 3;
    case StyleRole::String:
    case StyleRole::Attribute:
    case StyleRole::Addition:
      return 2;
    case StyleRole::Comment:
    case StyleRole::Punctuation:
    case StyleRole::Quote:
      return 0;
    case StyleRole::Removal:
      return 1;
    case StyleRole::Plain:
    case StyleRole::Emphasis:
    case StyleRole::Strong:
    case StyleRole::InlineCode:
      return std::nullopt;
    }
    return std::nullopt;
  }
} // namespace luciole
