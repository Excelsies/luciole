#pragma once

#include "incant/line_anchors.h"
#include "ui/controls/editor_extension.h"
#include "ui/controls/engine_editor_view.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

// What the applications added to an EngineEditorView. A view without additions has none of it.
struct EngineEditorView::Extras {
  enum class Shape : std::uint8_t {
    Text,   // underlined
    Lines,  // a bar beside the numbers
    Before, // between a line and the one above it
    After,  // under the last line
  };
  struct Shown {
    Shape shape = Shape::Text;
    EditorMarkKind kind = EditorMarkKind::Note;
    std::string message;
  };
  struct Added {
    std::uint32_t id = 0;
    EditorExtension what;
    std::vector<Shown> texts; // by the id of the mark in the engine, and so are the next
    std::vector<Shown> lines;
  };
  struct Element {
    std::uint32_t id = 0;
    std::uint32_t owner = 0;
    EditorElement::Place place = EditorElement::Place::Below;
    float width = 0;
    float height = 0;
    std::optional<std::uint32_t> line; // none until it is known
    InputArea* slot = nullptr;         // clips the node to the room of the text
    Node* node = nullptr;
  };

  // The engine's layers of marks: one for the elements, and two for each extension.
  static constexpr std::uint32_t kElementLayer = 0;
  static std::uint32_t textLayer(std::uint32_t id) { return id * 2; }
  static std::uint32_t lineLayer(std::uint32_t id) { return (id * 2) + 1; }

  // Shared so that one called may take itself away.
  std::vector<std::shared_ptr<Added>> added;
  std::uint32_t lastId = 0;
  bool opened = false;
  std::vector<luciole::incant::Selection> selections; // told last

  std::vector<Element> elements;
  std::uint32_t lastElement = 0;
  std::optional<luciole::incant::LineAnchors> anchors; // from the first element on
  double rowsScale = 0;                                // what the room for them was made for

  std::shared_ptr<Added> find(std::uint32_t extension) const; // none when it is not there
  const Shown* shown(const luciole::incant::Mark& mark) const;
};
