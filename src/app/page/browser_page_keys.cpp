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

  // Popups of the editor that take what was typed for them before they were there.
  bool editorsPopup(ActivePopup::Kind kind) {
    using enum ActivePopup::Kind;
    return kind == Uses || kind == RenameUses || kind == Menu;
  }
} // namespace

void BrowserPage::updateKeys() {
  const auto& snapshot = browser().model().snapshot();
  const bool loading = snapshot.status == luciole::DirectoryStatus::Loading
      || snapshot.status == luciole::DirectoryStatus::Idle
      || snapshot.location != browser().visited();
  const bool before = m_keys.page();
  const bool opened = m_keys.opening();
  m_keys.update(editorFocused(), browser().openings(), !loading);
  if (m_keys.page() != before) {
    showFileCursor();
    if (opened && !m_locationBar.textFocused()) {
      focusFileList();
    }
  }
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
  m_keys.open(browser().openings());
}

void BrowserPage::awaitEditor() { m_keys.goToEditor(); }

bool BrowserPage::pressesList(float x, float y) const {
  if (m_list == nullptr || m_workbench.coversFilePane() || sidebarOverlays(x, y)) {
    return false;
  }
  return m_miller.enabled() ? m_millerView->columnAt(x, y).has_value() : m_list->containsScenePoint(x, y);
}

bool BrowserPage::nobodysKey(const KeyboardEvent& event) {
  if (!event.pressed || KeySymbol::isModifier(event.sym)) {
    return false;
  }
  if (m_keys.nobody() && !m_locationBar.textFocused() && !m_renameController.editingFile()) {
    if (m_keys.comes(browser().openings())) {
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
  if (m_editing && m_editing->keeps(event, m_popupSurface != nullptr)) {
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

bool BrowserPage::lateKey(const KeyboardEvent& event) {
  updateKeys();
  if (m_popupSurface != nullptr ? !editorsPopup(m_activePopup.kind()) : !m_keys.editor()) {
    return false; // never the file list
  }
  routeKey(event);
  return true;
}

bool BrowserPage::lateText(const TextInputEdit& edit) {
  updateKeys();
  const bool popup = m_popupSurface != nullptr;
  if (popup ? !editorsPopup(m_activePopup.kind()) : !m_keys.editor()) {
    return false;
  }
  const auto* const area = (popup ? m_popupDispatcher : dispatcher()).focusedArea();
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
