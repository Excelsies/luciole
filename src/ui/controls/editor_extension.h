#pragma once

#include "core/input/key_chord.h"
#include "render/scene/node.h"
#include "ui/controls/editor_hooks.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// NOLINTBEGIN(readability-redundant-member-init) -- without them gcc warns where a field is left out
// A command an application adds to the editor. Its key is asked before the editor's own, so it can take one over; a key
// that types a character does not run it. `command.shortcut` shows the key unless it says something else.
struct EditorKeyCommand {
  EditorCommand command;
  KeyChord key = {};                 // none while its sym is 0
  std::function<bool()> mayRun = {}; // asked for the key and the menu; `command.enabled` when unset
};

// What one part of an application adds to an editor view, which knows nothing of it. Every field may stay empty. All
// calls come on the main thread once the view is up to date, so they may use the view, and also take this away.
struct EditorExtension {
  // The first rows of the text are there. When they are already, this comes right after the one who added it is done.
  std::function<void()> opened = {};
  // An edit, an undo or a new text from the file; the text has this revision now, unless another edit is on its way.
  std::function<void(std::uint64_t revision)> changed = {};
  // Another selection, or a caret at another place.
  std::function<void()> selectionChanged = {};
  // The file holds the text.
  std::function<void()> saved = {};
  // The view goes away. Nothing is called after this.
  std::function<void()> closed = {};

  // Their own group in the context menu.
  std::vector<EditorKeyCommand> commands = {};
  // Commands for a place in the text, as another group, asked each time the context menu opens there.
  std::function<std::vector<EditorCommand>(std::uint32_t position)> actions = {};
};

// What a mark says of its text, which decides its color.
enum class EditorMarkKind : std::uint8_t { Note, Added, Changed, Removed, Warning, Error };

// Bytes [start, end) of the text, underlined. The message shows while the pointer is on it.
struct EditorMark {
  std::uint32_t start = 0;
  std::uint32_t end = 0;
  EditorMarkKind kind = EditorMarkKind::Note;
  std::string message = {};
};

// Lines with a bar beside their numbers. No lines at all is the place before `first`, where something is missing.
struct EditorLineMark {
  std::uint32_t first = 0;
  std::uint32_t count = 1;
  EditorMarkKind kind = EditorMarkKind::Note;
  std::string message = {};
};

// Something of the application's inside the text. It stays with its line through every edit, and only one in view is
// laid out and drawn. The view owns the node; what is in it may take the pointer.
struct EditorElement {
  enum class Place : std::uint8_t {
    Beside, // after the line's end, as high as a line
    Below,  // between the line and the next one, as wide as the text
  };
  std::uint32_t line = 0;
  Place place = Place::Below;
  float width = 0;  // logical pixels, for one beside the line
  float height = 0; // logical pixels, for one below it
  std::unique_ptr<Node> node = {};
};
// NOLINTEND(readability-redundant-member-init)
