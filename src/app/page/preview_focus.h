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
  // for the same file (new colors, another encoding, a new size) keeps the keyboard.
  class PreviewFocus {
  public:
    // `focusList` puts the keyboard on the file list.
    PreviewFocus(
        const InputDispatcher& dispatcher, const ColumnPreviewView& view, const WorkbenchPreview& preview,
        std::function<void()> focusList
    );

    // Once per frame, after the preview was updated.
    void update();

  private:
    const InputDispatcher& m_dispatcher;
    const ColumnPreviewView& m_view;
    const WorkbenchPreview& m_preview;
    std::function<void()> m_focusList;
    std::optional<std::uint64_t> m_heldLoad; // loads the preview had started when the keyboard was in its content
  };
} // namespace luciole
