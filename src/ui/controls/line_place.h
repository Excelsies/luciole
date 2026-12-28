#pragma once

#include "incant/edited_text.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <variant>

namespace luciole {
  // A place in a text by its lines: a line, and how far inside it, which a line of many rows needs. The one who knows a
  // byte of the line gives that, and the one who knows only how much of the line is before the place gives that share.
  struct LinePlace {
    LinePlace(std::uint32_t at = 0) : line(at) {}   // NOLINT(google-explicit-constructor): a line is a place
    operator std::uint32_t() const { return line; } // NOLINT(google-explicit-constructor)

    std::uint32_t line = 0;
    std::optional<std::uint32_t> position; // of a byte of the line, from the start of the text
    double part = 0;                       // of the line, from 0 to 1
  };

  // Asks where a line starts and ends, in bytes of the text. `known` gets none when the engine does not tell.
  inline void askLineSpan(
      incant::EditedText& text, std::uint32_t line,
      std::move_only_function<void(std::optional<std::pair<std::uint32_t, std::uint32_t>> span)> known
  ) {
    text.ask(
        incant::request::read({{.firstLine = line, .lineCount = 2}}),
        [known = std::move(known)](incant::Reply reply) mutable {
          const auto* const lines = std::get_if<incant::Lines>(&reply);
          if (lines == nullptr || lines->parts.empty() || lines->parts.front().rows.empty()) {
            known(std::nullopt);
            return;
          }
          const auto& rows = lines->parts.front().rows;
          // A last line longer than a read gives: where it ends is not told.
          if (rows.size() == 1 && rows.front().cut) {
            known(std::nullopt);
            return;
          }
          const auto start = rows.front().position;
          const auto end =
              rows.size() > 1 ? rows[1].position : start + static_cast<std::uint32_t>(rows.front().text.size());
          known(std::pair(start, end));
        }
    );
  }
} // namespace luciole
