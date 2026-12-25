#pragma once

#include "editing/row_cells.h"
#include "incant/line_anchors.h"
#include "incant/protocol.h"
#include "ui/controls/engine_editor_view.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

// The folds of an EngineEditorView. A view has none of it until the pointer comes to the line numbers or a command
// folds.
struct EngineEditorView::Folds {
  // One layer of marks in the engine; the extensions have those from 2 on.
  static constexpr std::uint32_t kLayer = 1;
  static constexpr std::size_t kMostClosed = 20'000; // of two marks each, so that others have room
  // Lines asked for in one piece while some are hidden; those shown further down come one by one.
  static constexpr std::uint32_t kMostTogether = 512;

  explicit Folds(luciole::incant::EditedText& text)
      : anchors(text, kLayer, luciole::incant::LineAnchors::Follow::Text) {}

  // What can be folded, by the first line.
  std::vector<luciole::incant::Fold> known;
  std::optional<std::uint64_t> revision; // of the text they are in
  bool asking = false;
  std::vector<std::move_only_function<void()>> waiting; // for them

  struct Closed {
    std::uint32_t id = 0;
    std::uint32_t header = 0; // the line that stays
    std::uint32_t last = 0;
  };
  // Two for each closed fold, the header and the lines hidden with the line breaks around them. A fold opens when these
  // part or when hidden text changes, so that no edit is left out of sight. Marks see every edit, whoever made it.
  luciole::incant::LineAnchors anchors;
  std::uint32_t lastId = 0;
  std::vector<Closed> closed; // by the header
  bool movesCarets = false;   // out of the lines that are being hidden
  bool looksAgain = false;    // for hidden carets, once the text is settled

  bool hover = false;  // the pointer is over the line numbers
  bool onSign = false; // and over a sign that folds

  // Lines in view that are too far below the others for one window.
  std::vector<luciole::incant::request::LineRange> wanted;
  std::uint64_t wantedOf = 0;       // the text's revision they were asked for in
  std::vector<std::uint32_t> lines; // the numbers of the next
  std::vector<luciole::incant::Row> rows;
  std::vector<luciole::editing::RowCells> cells;
  std::vector<luciole::incant::Mark> marks;
  std::uint32_t question = 0; // the last one; an answer to another is dropped
  bool owed = false;
  Timer patience;
  bool waitedEnough = false;

  // Bytes that no caret is in: between the end of a header and the start of the next line shown.
  struct Hidden {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    bool holds(std::uint32_t position) const { return position > start && position < end; }
  };
  Hidden hiddenBy(std::size_t anchor) const; // the lines hidden, by their index in `anchors`
  std::vector<Hidden> hidden() const;        // those not in another one, in order

  std::vector<luciole::editing::LineRows::Range> hiddenLines() const;
  bool hides(std::uint32_t line) const;
  const Closed* closedAt(std::uint32_t line) const;
  const luciole::incant::Fold* knownAt(std::uint32_t line) const;
};
