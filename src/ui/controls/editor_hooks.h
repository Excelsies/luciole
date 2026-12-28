#pragma once

#include "render/scene/input_area.h"
#include "render/scene/node.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace luciole::incant {
  struct Places;
}

// A command of the editor as a menu shows it.
struct EditorCommand {
  std::string label;
  std::optional<std::string> shortcut;
  bool enabled = true;
  std::function<void()> run;             // may be called later, when the view may be gone
  std::optional<bool> on = std::nullopt; // whether a command that switches something finds it on
  std::string glyph = {};                // NOLINT(readability-redundant-member-init): the icon a menu shows
  // For a command that opens a submenu instead of running: makes row `row` of the shown menu, whose id is `id`, open
  // it.
  std::function<void(std::size_t row, int id)> submenu = {}; // NOLINT(readability-redundant-member-init)
};

// What an application takes part in of an editor view, which knows nothing of the application itself. Every field may
// stay empty: the view then does what its comment says, and nothing is prepared for a hook nobody set. A hook is
// called on the main thread, and never while the view changes its own state, so it may use the view.
struct EditorHooks {
  // Ctrl+S. Nothing happens when unset.
  std::function<void()> saveRequested;
  // Escape with a single caret. Nothing happens when unset.
  std::function<void()> escape;
  // The view has something new to draw: update() wants a call before the next layout.
  std::function<void()> frameNeeded;
  // The same for what only the pointer changed, a link or the signs of folds: update() then leaves the layout as it is.
  // frameNeeded is called when unset.
  std::function<void()> redrawNeeded;
  // The keyboard modifiers held now (KeyMod bits), for the pointer; none when unset.
  std::function<std::uint32_t()> modifiers;
  // An area inside the view wants the keyboard. Without it there is no find bar, whose fields need it.
  std::function<void(InputArea& area)> focusWanted;
  // The secondary button or the menu key at a place of the view: the commands there, in groups. No menu opens when
  // unset.
  std::function<void(std::vector<std::vector<EditorCommand>> groups, LayoutRect at)> menuWanted;
  // Find All Uses, with those in this text. When unset the view lists them itself.
  std::function<void(luciole::incant::Places uses)> usesWanted;
  // Why a command came to nothing, as a sentence for the user. Nobody hears it when unset.
  std::function<void(const std::string& sentence)> said;
  // Rename the name of these places in this text and wherever else it is used. The command is not there when unset.
  std::function<void(luciole::incant::Places uses)> renameWanted;
  // Go to Declaration of a name this text does not declare, or only imports. When unset the view goes to the import, or
  // to the uses here.
  std::function<void(std::string name)> declarationWanted;
  // The caret is about to jump away from this position. Going back is the application's, which may hold other texts.
  std::function<void(std::uint32_t position)> jumping;
  // Go Back, and whether there is a place to go back to. The command is not there when either is unset.
  std::function<void()> goBack;
  std::function<bool()> mayGoBack;
  // Whether the text is being left while keys for it are still being done: a paste then comes into it though the
  // keyboard is elsewhere. Never when unset.
  std::function<bool()> leaving;
  // Wrap Long Lines, to be on or off from now on: the application calls setWrapped(), as it may keep the choice for
  // other texts. The command is not there when unset, nor with an engine that breaks no lines.
  std::function<void(bool on)> wrapWanted;
};
