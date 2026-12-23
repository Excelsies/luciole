#pragma once

#include <cstdint>
#include <functional>
#include <optional>

class InputDispatcher;

namespace luciole {
  class ColumnPreviewView;
  class WorkbenchPreview;

  // Gives the keyboard back to the file list when the content of the column preview that had it goes away, as it does
  // when the preview follows another file: otherwise the list's keys stay dead until a click or Escape. Content kept
  // for the same file (new colors, another encoding, a new size) keeps the keyboard. It also gives the keyboard back to
  // the preview's text when the encoding dropdown that had it closes, by a choice or without one.
  class PreviewFocus {
  public:
    // `focusList` puts the keyboard on the file list.
    PreviewFocus(
        InputDispatcher& dispatcher, const ColumnPreviewView& view, const WorkbenchPreview& preview,
        std::function<void()> focusList
    );

    // Once per frame, after the preview was updated.
    void update();

  private:
    InputDispatcher& m_dispatcher;
    const ColumnPreviewView& m_view;
    const WorkbenchPreview& m_preview;
    std::function<void()> m_focusList;
    std::optional<std::uint64_t> m_heldLoad; // loads the preview had started when the keyboard was in its content
    bool m_dropdownOpen = false;             // an encoding dropdown was open at the last frame
  };
} // namespace luciole
