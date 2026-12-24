#pragma once

#include "ui/controls/flex.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

class Button;
class Label;
class Segmented;

namespace luciole {
  // What a file's preview says of its changes since the last commit.
  struct ColumnPreviewChanges {
    bool offered = false;   // the file is one of a repository
    bool open = false;      // its changes take the place of its text
    bool available = false; // they can be opened
    bool unchanged = false; // there are none, which the button says
    // Why not, the tooltip of the button that opens them.
    std::string reason = {}; // NOLINT(readability-redundant-member-init): states use designated initializers.
    bool sideBySide = false;
    bool ignoresBlanks = false;
    std::size_t changes = 0;
    std::optional<std::size_t> inView = std::nullopt; // the change gone to or in view
    std::uint32_t added = 0;                          // lines
    std::uint32_t removed = 0;
    // A sentence under the buttons; empty for none.
    std::string note = {}; // NOLINT(readability-redundant-member-init)
    bool operator==(const ColumnPreviewChanges&) const = default;
  };

  // The controls of a view of changes, under a preview's header while one is open: back to the file, inline or side by
  // side, the previous and the next change with their count, and whether blanks count. They wrap onto further lines in
  // a narrow pane.
  class ColumnPreviewChangesRow final : public Flex {
  public:
    ColumnPreviewChangesRow();

    void setChanges(const ColumnPreviewChanges& changes);
    // Ignores sizes that are not positive and finite.
    void setTextSize(float size);
    // While true, a press on a control leaves the keyboard where it is.
    void setKeepsKeyboard(bool keeps);

    Button& closeButton() const noexcept { return *m_close; }
    Segmented& layoutChoice() const noexcept { return *m_layout; }
    Button& previousButton() const noexcept { return *m_previous; }
    Button& nextButton() const noexcept { return *m_next; }
    Button& blanksButton() const noexcept { return *m_blanks; }
    const Label& countLabel() const noexcept { return *m_count; }

    std::function<void()> onClose;
    std::function<void(bool sideBySide)> onLayoutChosen;
    std::function<void(bool forward)> onStep;
    std::function<void(bool ignore)> onIgnoreBlanks;

  private:
    ColumnPreviewChanges m_changes;
    float m_textSize = 0;
    Button* m_close = nullptr;
    Segmented* m_layout = nullptr;
    Button* m_previous = nullptr;
    Button* m_next = nullptr;
    Label* m_count = nullptr;
    Button* m_blanks = nullptr;
  };
} // namespace luciole
