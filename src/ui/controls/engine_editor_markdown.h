#pragma once

#include "incant/protocol.h"
#include "ui/controls/engine_editor_view.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

// Where the code blocks of a Markdown text are, for an EngineEditorView that shows one. A view of another text has
// none of it.
struct EngineEditorView::Markdown {
  // Lines [first, last).
  struct Lines {
    std::uint32_t first = 0;
    std::uint32_t last = 0;
  };

  static bool within(const std::vector<Lines>& all, std::uint32_t line) {
    return std::ranges::any_of(all, [line](const auto& one) { return line >= one.first && line < one.last; });
  }

  std::vector<Lines> code;           // the code inside code blocks
  std::vector<Lines> plain;          // blocks in which a mark styles nothing: code, fences and front matter
  std::vector<std::uint32_t> fences; // the lines that open one, whose language is shaded
  Lines asked;                       // what the last question was about
  std::uint64_t edits = 0;           // the text's answered edits then
  bool answered = false;             // the lists above are those of `asked`
  bool asking = false;
};
