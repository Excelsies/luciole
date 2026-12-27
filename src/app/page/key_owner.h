#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace luciole {
  // Who has a page's keys while no popup is open: the page with its file list, its editor, or nobody. Keys typed for
  // the editor must not open, rename or remove files, so three rules hold, here and nowhere else:
  //
  // 1. Who shows a caret and has the focus has all keys. With the focus in the text or a field of it the editor has
  //    them, whatever else is going on. Once that focus is gone nobody has them, whatever took it away, and the page
  //    gets them back only by an act of the user that leads there.
  // 2. A folder the user opened can keep keys from the list and never from the editor, and it always ends: the folder
  //    is shown, it cannot be opened, or the user goes to the text or to the list. One that takes too long keeps no
  //    keys any more, and the list still has them when it is shown and the user went nowhere else.
  // 3. What was typed for the editor and had to wait goes only to the editor, or to a popup that the editor opened
  //    itself. That one is known by its number and not by its kind, as others have menus too.
  //
  // The page owns the one there is and asks it for every key and every text of an input method. Main thread only.
  class KeyOwner {
  public:
    using Clock = std::chrono::steady_clock;
    // So long keys do nothing for a folder: longer than mounting a drive is given, which says itself that it takes too
    // long.
    static constexpr std::chrono::seconds kPatience{15};

    // What the page lists, by the folders its browser was told to open so far. Each column of folders has a browser of
    // its own.
    struct Folders {
      const void* browser = nullptr;
      std::uint64_t opened = 0;
      bool operator==(const Folders&) const = default;
    };

    // The page and its file list have the keys.
    bool page() const noexcept { return m_has == Has::Page; }
    bool editor() const noexcept { return m_has == Has::Editor; }
    bool nobody() const noexcept { return m_has == Has::Nobody; }
    // The user opened a folder that is not shown yet, and not long ago.
    bool opening() const noexcept { return m_opening && !m_opening->late; }
    // And the browser was told to open it. Else it may never come, as when a drive has to be mounted first.
    bool comes(const Folders& now) const noexcept { return opening() && now != m_opening->before; }
    // It takes too long.
    bool late() const noexcept { return m_opening && m_opening->late; }

    // Brings it up to date: whether the editor has the focus, and whether what the page lists is all there. To be told
    // whenever one of these may have changed, and before a key.
    void update(bool editorFocused, const Folders& folders, bool shown, Clock::time_point now) noexcept {
      if (editorFocused) {
        m_has = Has::Editor;
        m_opening.reset();
        return;
      }
      if (m_has == Has::Editor) {
        m_has = Has::Nobody;
      }
      if (!m_opening) {
        return;
      }
      const bool told = folders != m_opening->before;
      m_opening->late = m_opening->late || now >= m_opening->until;
      if (m_opening->late && told && std::exchange(m_opening->folder, folders).value_or(folders) != folders) {
        m_opening.reset(); // another one, which the user did not ask for
      } else if (shown && told) {
        goToPage();
      }
    }
    // The user is in a field or at a control now. A folder that comes late is not to take the keys from there.
    void goesElsewhere() noexcept {
      if (late()) {
        m_opening.reset();
      }
    }

    // The user went to the file list.
    void goToPage() noexcept {
      m_has = Has::Page;
      m_opening.reset();
    }
    // The user opens a folder: the list has the keys once it is shown. The page keeps them if it has them.
    void open(const Folders& before, Clock::time_point now) noexcept {
      if (m_has != Has::Page) {
        m_has = Has::Nobody;
        m_opening = Opening{.before = before, .until = now + kPatience, .folder = {}};
      }
    }
    // What the page lists is the folder that the user opens: a column that is there already.
    void opensListed() noexcept {
      if (m_opening) {
        m_opening->before = {};
      }
    }
    // Nothing more is done to open it. True when it will not come, so the text gets the focus back if there is one.
    bool stopOpening(const Folders& now) noexcept {
      if (!m_opening || now != m_opening->before) {
        return false;
      }
      m_opening.reset();
      return true;
    }
    // A file is on its way to the editor.
    void goToEditor() noexcept {
      m_has = m_has == Has::Page ? Has::Nobody : m_has;
      m_opening.reset();
    }

    // The editor opened the popup of this number.
    void editorOpens(std::uint64_t popup) noexcept { m_popup = popup; }
    bool editorsPopup(std::uint64_t popup) const noexcept { return m_popup == popup; }
    // Whether what was typed for the editor before may be given to what has the keyboard now: the open popup, or the
    // window without one.
    bool takesLate(std::optional<std::uint64_t> popup) const noexcept {
      return popup ? editorsPopup(*popup) : editor();
    }

  private:
    enum class Has : std::uint8_t { Page, Editor, Nobody };
    struct Opening {
      Folders before;
      Clock::time_point until;
      std::optional<Folders> folder; // the one that comes late
      bool late = false;
    };
    Has m_has = Has::Page;
    std::optional<Opening> m_opening;
    std::optional<std::uint64_t> m_popup;
  };
} // namespace luciole
