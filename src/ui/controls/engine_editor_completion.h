#pragma once

#include "core/timer_manager.h"
#include "incant/protocol.h"
#include "ui/controls/engine_editor_view.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace luciole {
  class NameList;
} // namespace luciole

// The names an EngineEditorView offers for the one that is being typed. A view has none of it until it is asked for
// names, or told to offer them while typing.
struct EngineEditorView::Completion {
  static constexpr std::chrono::milliseconds kPause{250}; // in typing, before names are looked for by themselves

  bool whileTyping = false;
  Timer pause;                // runs only after a letter typed while `whileTyping`
  std::uint32_t question = 0; // the last one; an answer to another is dropped
  bool waiting = false;       // for its answer
  std::uint64_t revision = 0; // of the text the names and the question are for
  bool due = false;           // a question for the text after the edit being sent
  bool byItself = false;      // the names came without being asked for, so none is marked until a key does it
  bool moved = false;         // a key has marked the one that is

  std::uint32_t start = 0;                         // where the name does
  std::string part;                                // what is before the caret of the name
  std::vector<luciole::incant::Names::Name> names; // as answered, which was for a part that `part` starts with
  std::vector<std::size_t> shown;                  // indexes of those that start with `part`
  luciole::NameList* list = nullptr;               // while there are any
};
