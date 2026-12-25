#pragma once

#include "incant/protocol.h"
#include "ui/controls/engine_editor_view.h"

#include <cstdint>
#include <optional>
#include <vector>

// The rows of an EngineEditorView whose lines are broken at its width. A view that never does that has none of it.
struct EngineEditorView::Wrap {
  bool on = false;
  bool lost = false; // the engine does not break this text

  // A layout, and the elements its lines are listed for, one each. Its number is 0 when there is none.
  struct LaidOut {
    luciole::incant::request::Layout layout;
    std::vector<std::uint32_t> listedFor;
    bool sameLines(const LaidOut& other) const {
      return layout.hidden == other.layout.hidden && layout.listed == other.layout.listed;
    }
  };
  // What there is to be, with the number of the one asked for last.
  LaidOut wanted(const EngineEditorView& view) const;
  LaidOut asked; // last
  LaidOut shown; // the one of the rows heard last
  std::uint32_t lastNumber = 0;

  // What is at the top of the view. It is taken again after a scroll or an edit and never after a layout, so that a
  // width changed and changed back leads to the same row.
  struct Place {
    std::uint32_t position = 0;
    std::uint32_t line = 0;
    double into = 0; // device pixels below the row's top
    double top = 0;  // where the view stands for it
    std::uint64_t edits = 0;
    std::uint32_t rowCount = 0; // of the text then; 0 while none was taken, which is the start of the text
  };
  Place place;
  bool seeks = false;                // the row of the place is not known yet
  std::optional<std::uint32_t> goal; // the line that is to be at the top

  Timer patience; // runs while the picture waits for rows or for lines to go
  bool waitedEnough = false;
};
