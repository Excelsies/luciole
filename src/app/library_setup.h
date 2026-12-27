#pragma once
namespace luciole {
  void initializeLibrary();
  // Binds lib controls to the active keybinds, read on every key.
  void installKeybindMatchers();
} // namespace luciole
