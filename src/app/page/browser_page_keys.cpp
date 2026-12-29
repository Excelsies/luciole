#include "app/page/browser_page.h"
#include "app/page/preview_edit_keys.h"
#include "config/keybinds.h"
#include "core/input/key_symbols.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"
#include "ui/browser/action_shortcuts.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/text_input_client.h"
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

// Who gets a key of the page, and what an input method makes of keys. See KeyOwner for the rule.
namespace {
  using K = luciole::KeybindCommand;
  using Action = luciole::BrowserAction;

  bool focusMoves(const KeyboardEvent& event) {
    return luciole::keybindMatches(K::FocusNext, event.sym, event.modifiers)
        || luciole::keybindMatches(K::FocusPrevious, event.sym, event.modifiers);
  }

  // The application's own commands, which none of the files listed gets.
  bool ownCommand(const KeyboardEvent& event) {
    return luciole::leavesEditedFile(event.sym, event.modifiers)
        || luciole::keybindMatches(K::Fullscreen, event.sym, event.modifiers)
        || luciole::shortcutAction(
               {Action::Settings, Action::KeyboardShortcuts, Action::EditLocation, Action::Refresh,
                Action::ShowSidebar},
               event.sym, event.modifiers
        )
               .has_value();
  }
} // namespace

luciole::KeyOwner::Folders BrowserPage::folders() const {
  return {.browser = &browser(), .opened = browser().openings()};
}

bool BrowserPage::showsFolder() const {
  const auto status = browser().model().snapshot().status;
  return status != luciole::DirectoryStatus::Loading && status != luciole::DirectoryStatus::Idle;
}

void BrowserPage::updateKeys() {
  const auto now = luciole::KeyOwner::Clock::now();
  if (atControl() && m_dispatcher->focusedArea() != m_openedFrom) {
    m_keys.goesElsewhere();
  }
  const bool before = m_keys.page();
  const bool opened = m_keys.opening() || m_keys.late();
  m_keys.update(editorFocused(), folders(), showsFolder(), now);
  if (m_keys.page() != before) {
    showFileCursor();
    if (opened && !m_locationBar.textFocused()) {
      focusFileList();
    }
  }
}

bool BrowserPage::atControl() const {
  const auto* const focused = m_dispatcher != nullptr ? m_dispatcher->focusedArea() : nullptr;
  return focused != nullptr && (m_list == nullptr || focused != m_list->focusArea());
}

void BrowserPage::showFileCursor() {
  m_browserDirty = true;
  if (m_surface != nullptr) {
    m_surface->requestUpdate();
  }
}

bool BrowserPage::hasKeys() {
  updateKeys();
  return m_keys.page();
}

bool BrowserPage::listHasKeys() const {
  return m_keys.page()
      && m_list != nullptr
      && m_dispatcher != nullptr
      && m_dispatcher->focusedArea() == m_list->focusArea();
}

void BrowserPage::goToList() {
  if (m_editing) {
    m_editing->stay();
  }
  if (!m_keys.page()) {
    m_revealTargets.clear(); // the file the editor was to go to
    showFileCursor();
  }
  m_keys.goToPage();
}

void BrowserPage::opensFolder() {
  if (m_editing) {
    m_editing->stay();
  }
  updateKeys();
  m_keys.open(folders(), luciole::KeyOwner::Clock::now());
  if (editorFocused()) {
    focusFileList(); // else the text would still show a caret and have the keys
  }
  m_openedFrom = m_dispatcher != nullptr ? m_dispatcher->focusedArea() : nullptr;
}

void BrowserPage::folderSettled() {
  updateKeys();
  const bool stopped = m_keys.stopOpening(folders());
  if (atControl()) {
    return; // the user went on elsewhere
  }
  if (stopped && m_editing) {
    m_editing->refocus();
  } else if (m_keys.page()) {
    focusFileList();
  }
}

void BrowserPage::awaitEditor() { m_keys.goToEditor(); }

void BrowserPage::editorOpensPopup() {
  if (m_popupSurface != nullptr) {
    m_keys.editorOpens(m_activePopup.generation());
  }
}

bool BrowserPage::editorMayOpen() const {
  return m_popupSurface == nullptr || m_keys.editorsPopup(m_activePopup.generation());
}

bool BrowserPage::pressesList(float x, float y) const {
  if (m_list == nullptr || m_workbench.coversFilePane()) {
    return false;
  }
  return m_miller.enabled() ? m_millerView->columnAt(x, y).has_value() : m_list->containsScenePoint(x, y);
}

bool BrowserPage::nobodysKey(const KeyboardEvent& event) {
  if (!event.pressed || KeySymbol::isModifier(event.sym)) {
    return false;
  }
  if (m_keys.nobody() && !m_locationBar.textFocused()) {
    if (m_keys.comes(folders())) {
      if (!ownCommand(event)) {
        return true; // it is not for the folder before
      }
    } else if (luciole::keybindMatches(K::Cancel, event.sym, event.modifiers)) {
      goToList();
      focusFileList();
      m_fileKeys.focusEntered();
      m_editing->heard();
      return true;
    } else if (focusMoves(event)) {
      goToList();
    } else if (!ownCommand(event)) {
      // A control that the user pressed has the keys it takes, as Space.
      const auto* const focused = dispatcher().focusedArea();
      if (focused != nullptr && focused != m_list->focusArea() && !m_workbench.key(event)) {
        dispatcher().keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
      }
      return true;
    }
  }
  if (m_editing) {
    m_editing->heard();
  }
  return false;
}

void BrowserPage::keyboard(const KeyboardEvent& event) {
  if (m_dismissed == m_activePopup.generation()) {
    closePopup(); // keys that come together with the one that dismissed it are not for it any more
  }
  updateKeys();
  // A menu or dialog of others has its keys at once, whatever the editor is doing.
  const bool popup = m_popupSurface != nullptr;
  const bool others = !editorMayOpen() && m_activePopup.kind() != ActivePopup::Kind::SaveChanges;
  // The menu of a text field has all keys while it is open.
  if (m_editing && !others && !m_textMenu.isOpen() && m_editing->keeps(event, popup)) {
    return;
  }
  const bool inField = m_keys.nobody() && m_popupSurface == nullptr && m_locationBar.textFocused();
  routeKey(event);
  updateKeys();
  // From a field that the user went to, a key such as Down leads on to the list.
  if (inField && !m_keys.opening() && m_list != nullptr && dispatcher().focusedArea() == m_list->focusArea()) {
    goToList();
  }
}

bool BrowserPage::takesLate() {
  updateKeys();
  return m_keys.takesLate(m_popupSurface != nullptr ? std::optional(m_activePopup.generation()) : std::nullopt);
}

bool BrowserPage::lateKey(const KeyboardEvent& event) {
  if (!takesLate()) {
    return false;
  }
  routeKey(event);
  return true;
}

bool BrowserPage::lateText(const TextInputEdit& edit) {
  if (!takesLate()) {
    return false;
  }
  const auto* const area = (m_popupSurface != nullptr ? m_popupDispatcher : dispatcher()).focusedArea();
  auto* const client = area != nullptr ? area->textInputClient() : nullptr;
  if (client == nullptr) {
    return false;
  }
  client->textInputApplyEdit(edit);
  return true;
}

bool BrowserPage::listTakesText(const TextInputEdit& edit) {
  updateKeys();
  return !(m_editing && m_editing->keepsText(edit)) && listHasKeys();
}
