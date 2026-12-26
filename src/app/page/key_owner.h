#pragma once

#include <cstdint>
#include <optional>

namespace luciole {
  // Who has a page's keys while no popup is open: the page with its file list, its editor, or nobody. The editor has
  // them as long as its text or a field of it has the focus. After that nobody has them, whatever took the focus away:
  // keys typed for the editor must not open, rename or remove files. The page gets them back only by an act of the
  // user that leads there. The page owns the one there is and asks it for every key and every text of an input method.
  class KeyOwner {
  public:
    // The page and its file list have the keys.
    bool page() const noexcept { return m_has == Has::Page; }
    bool editor() const noexcept { return m_has == Has::Editor; }
    bool nobody() const noexcept { return m_has == Has::Nobody; }
    // The user opened a folder that is not shown yet.
    bool opening() const noexcept { return m_opening.has_value(); }
    // And after `openings` folders it is on its way. Else it may never come, as when it cannot be opened.
    bool comes(std::uint64_t openings) const noexcept { return m_opening && openings != *m_opening; }

    // Brings it up to date: whether the editor has the focus now, how many folders the page's browser was told to open
    // so far, and whether it shows the last one. To be told whenever one of these may have changed, and before a key.
    void update(bool editorFocused, std::uint64_t openings, bool shown) noexcept {
      if (m_opening) {
        if (openings == *m_opening || !shown) {
          m_has = Has::Nobody; // what is shown is the folder before, and what is edited a file of it
        } else if (editorFocused) {
          m_has = Has::Editor; // which closes, or asks about its changes
        } else {
          goToPage();
        }
      } else if (editorFocused) {
        m_has = Has::Editor;
      } else if (m_has == Has::Editor) {
        m_has = Has::Nobody;
      }
    }

    // The user went to the file list.
    void goToPage() noexcept {
      m_has = Has::Page;
      m_opening.reset();
    }
    // The user opens a folder, after so many: the list has the keys once that one is shown.
    void open(std::uint64_t openings) noexcept {
      if (m_has != Has::Page) {
        m_has = Has::Nobody;
        m_opening = openings;
      }
    }
    // A file is on its way to the editor, or the editor has a key: no folder that was opened leads to the list any
    // more.
    void goToEditor() noexcept {
      m_has = m_has == Has::Page ? Has::Nobody : m_has;
      m_opening.reset();
    }

  private:
    enum class Has : std::uint8_t { Page, Editor, Nobody };
    Has m_has = Has::Page;
    std::optional<std::uint64_t> m_opening;
  };
} // namespace luciole
