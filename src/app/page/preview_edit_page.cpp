#include "app/page/preview_edit_page.h"

#include "app/page/active_popup.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_question.h"
#include "app/page/rename_dialog.h"
#include "app/page/uses_dialog.h"
#include "app/page/workbench_session.h"
#include "browser/browser_controller.h"
#include "clipboard/text_clipboard.h"
#include "core/log.h"
#include "incant/engine_path.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/button.h"
#include "ui/controls/context_menu.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "wayland/popup_surface.h"
#include "wayland/wayland_seat.h"

#include <string>
#include <utility>

namespace {
  constexpr Logger kLog("text-engine");

  InputArea::KeyData keyData(const KeyboardEvent& event) {
    return {
        .sym = event.sym,
        .utf32 = event.utf32,
        .modifiers = event.modifiers,
        .pressed = event.pressed,
        .preedit = event.preedit
    };
  }

  KeyboardEvent keyboardEvent(const InputArea::KeyData& key) {
    return {
        .sym = key.sym, .utf32 = key.utf32, .modifiers = key.modifiers, .pressed = key.pressed, .preedit = key.preedit
    };
  }

  void showCommands(PageContext& page, const std::vector<std::vector<EditorCommand>>& groups, LayoutRect at) {
    std::vector<ContextMenuControlEntry> entries;
    std::vector<std::function<void()>> runs;
    // The rows that open a submenu, with what attaches it.
    std::vector<std::pair<std::size_t, std::function<void(std::size_t row, int id)>>> submenus;
    for (const auto& group : groups) {
      if (!entries.empty()) {
        entries.push_back({.id = -1, .label = {}, .enabled = false, .separator = true});
        runs.emplace_back(); // an entry's id is its row
      }
      for (const auto& command : group) {
        if (command.submenu && command.enabled) {
          submenus.emplace_back(entries.size(), command.submenu);
        }
        entries.push_back(
            {.id = static_cast<std::int32_t>(entries.size()),
             .label = command.label,
             .enabled = command.enabled,
             .hasSubmenu = static_cast<bool>(command.submenu),
             .checkmark = command.on.has_value(),
             .toggleState = command.on.value_or(false) ? 1 : 0,
             .glyph = command.glyph,
             .shortcut = command.shortcut}
        );
        runs.push_back(command.run);
      }
    }
    page.showContextMenu(
        std::move(entries),
        [runs = std::move(runs)](int id) {
          if (id >= 0 && static_cast<std::size_t>(id) < runs.size()) {
            runs[static_cast<std::size_t>(id)]();
          }
        },
        at
    );
    for (const auto& [row, attach] : submenus) {
      attach(row, static_cast<int>(row));
    }
    page.editorOpensPopup();
  }

  void showUses(PageContext& page, luciole::PreviewEditController::Uses uses) {
    auto program = luciole::incant::findEngine(luciole::incant::EnginePlaces::fromProcess());
    if (!program) {
      kLog.warn("only this file is searched: {}", program.error());
    }
    // The popup's close, whatever closes it, ends the search.
    auto dialog = std::make_shared<luciole::UsesDialog>(
        uses.file, std::move(uses.places), program ? std::optional(*program) : std::nullopt,
        luciole::UsesDialog::Hooks{
            .close = [&page] { page.dismissPopup(); },
            .changed =
                [&page] {
                  if (page.activePopup().kind() == ActivePopup::Kind::Uses) {
                    page.popupSurface()->requestLayout();
                  }
                },
            .chosen =
                [&page, choose = std::move(uses.choose)](const luciole::TextTarget& target) {
                  page.dismissPopup();
                  choose(target);
                },
            .listed = std::move(uses.listed),
        },
        std::move(uses.turn)
    );
    page.showDialog(dialog->takeRoot(), DialogWidth::Medium);
    if (page.popupSurface() == nullptr) {
      return;
    }
    page.activePopup().bind(ActivePopup::Kind::Uses, [dialog] mutable { dialog.reset(); });
    page.editorOpensPopup();
    page.popupDispatcher().setFocus(&dialog->focusArea());
  }

  void showRename(PageContext& page, luciole::PreviewEditController::Renaming renaming) {
    // Set once the dialog is there; its hooks are called later only.
    auto dialog = std::make_shared<std::unique_ptr<luciole::RenameDialog>>();
    const std::weak_ptr open = dialog;
    auto from = renaming.places.name;
    *dialog = std::make_unique<luciole::RenameDialog>(
        renaming.file, std::move(renaming.places), renaming.program,
        luciole::RenameDialog::Hooks{
            .close = [&page] { page.dismissPopup(); },
            .changed =
                [&page] {
                  if (page.activePopup().kind() == ActivePopup::Kind::RenameUses) {
                    page.popupSurface()->requestLayout();
                  }
                },
            .start =
                [open, from = std::move(from), start = std::move(renaming.start)](luciole::RenameChoice choice) {
                  start(
                      from, std::move(choice),
                      {
                          .told =
                              [open](const luciole::ProjectRename::Told& told) {
                                if (const auto dialog = open.lock(); dialog && *dialog) {
                                  (*dialog)->tell(told);
                                }
                              },
                          .ended =
                              [open] {
                                if (const auto dialog = open.lock(); dialog && *dialog) {
                                  (*dialog)->ended();
                                }
                              },
                      }
                  );
                },
            .focus = [&page](InputArea& area) { page.popupDispatcher().setFocus(&area); },
        }
    );
    page.showDialog((*dialog)->takeRoot(), DialogWidth::Medium);
    if (page.popupSurface() == nullptr) {
      return;
    }
    // The popup's close, whatever closes it, ends the search, and the renaming after the file it is at.
    page.activePopup().bind(ActivePopup::Kind::RenameUses, [dialog, stop = std::move(renaming.stop)] mutable {
      stop();
      dialog.reset();
    });
    page.editorOpensPopup();
    page.popupDispatcher().setFocus((*dialog)->field().inputArea());
  }

  void showFile(PageContext& page, const luciole::Location& file, const std::optional<luciole::Location>& list) {
    const auto parent = list ? list : file.parent();
    if (!parent) {
      return;
    }
    // Opened anew it is shown without the filter, under which the file may not be listed.
    const auto& model = page.browser().model();
    if (model.snapshot().location != parent
        || (!page.browser().searchQuery().empty() && !luciole::rowOf(model, file))) {
      page.browser().open(*parent);
      page.keepViewOnVisit(); // the editor is in the view there is
    }
    page.revealOnReload({file});
    page.requestSync();
  }
} // namespace

std::unique_ptr<luciole::PreviewEditController> pagePreviewEditor(
    PageContext& page, std::function<void()> redraw, std::function<std::uint32_t()> modifiers,
    std::function<void(const luciole::Location& file, std::size_t row, int id)> scripts,
    std::function<void(const luciole::Location& location)> launch, std::function<void(bool prose, bool on)> wrapChosen
) {
  // The parts of the question while it is open; the dialog owns them.
  auto shown = std::make_shared<luciole::SaveQuestion>();
  return std::make_unique<luciole::PreviewEditController>(luciole::PreviewEditController::Hooks{
      .frameNeeded = [&page] { page.surface().requestUpdate(); },
      .modifiers = std::move(modifiers),
      .clipboard = &page.clipboard(),
      .focused = [&page](const InputArea& area) { return page.dispatcher().focusedArea() == &area; },
      .focus =
          [&page](InputArea& area) {
            if (page.active()) {
              page.dispatcher().setFocus(&area);
            }
          },
      .focusList =
          [&page](bool asked) {
            if (page.active()) {
              if (asked) {
                page.goToList();
              }
              page.focusFileList();
            }
          },
      .reveal =
          [&page](const luciole::Location& file) {
            if (luciole::restoreCursor(page.browser().model(), file)) {
              page.requestSync();
            }
          },
      .select =
          [&page](const luciole::Location& file) {
            if (!luciole::selectFile(page.browser().model(), file)) {
              return false;
            }
            page.requestSync();
            return true;
          },
      .saved =
          [&page](const luciole::Location& file) {
            if (luciole::listsRecentFile(page.browser().model(), file)) {
              page.scrollToOnReload(file);
              page.browser().refresh();
            }
          },
      .mayAsk = [&page] { return page.active() && page.popupAvailable() && page.popupSurface() == nullptr; },
      .ask =
          [&page, shown](luciole::PreviewEditController::Question question) {
            // No and the header's close button close the dialog; its close, Escape included, is an answer only when
            // No was pressed first.
            auto parts =
                luciole::pageSaveQuestion(question.name, question.save, question.no, [&page] { page.dismissPopup(); });
            if (question.replaces) {
              luciole::asksToReplace(parts, question.name, question.missing);
            }
            luciole::showQuestionSentence(parts, question.sentence);
            luciole::offersSave(parts, question.saves);
            page.showDialog(std::move(parts.root), DialogWidth::Small);
            if (page.popupSurface() == nullptr) {
              return false;
            }
            *shown = std::move(parts);
            page.activePopup().bind(ActivePopup::Kind::SaveChanges, [shown, closed = std::move(question.closed)] {
              *shown = {};
              closed();
            });
            page.popupDispatcher().setFocus(shown->save->inputArea());
            return true;
          },
      .tell =
          [&page, shown](const std::string& sentence, bool saves) {
            if (shown->sentence != nullptr && page.activePopup().kind() == ActivePopup::Kind::SaveChanges) {
              luciole::showQuestionSentence(*shown, sentence);
              luciole::offersSave(*shown, saves);
              page.popupSurface()->requestLayout();
            }
          },
      .dismiss =
          [&page] {
            if (page.activePopup().kind() == ActivePopup::Kind::SaveChanges) {
              page.dismissPopup();
            }
          },
      .menu = [&page](const auto& groups, LayoutRect at) { showCommands(page, groups, at); },
      .uses = [&page](auto uses) { showUses(page, std::move(uses)); },
      .open = [&page](
                  const luciole::Location& file, const std::optional<luciole::Location>& list
              ) { showFile(page, file, list); },
      .showEditor = [&page] { page.showViewMode(luciole::ViewMode::Workbench); },
      .listsRecent =
          [&page](const luciole::Location& file) { return luciole::listsRecentFile(page.browser().model(), file); },
      .redrawNeeded = std::move(redraw),
      .scripts = std::move(scripts),
      .listed =
          [&page](const luciole::Location& file) { return luciole::rowOf(page.browser().model(), file).has_value(); },
      .link = std::move(launch),
      .lateKey = [&page](const InputArea::KeyData& key) { return page.lateKey(keyboardEvent(key)); },
      .lateText = [&page](const TextInputEdit& edit) { return page.lateText(edit); },
      .awaited = [&page] { page.awaitEditor(); },
      .rename = [&page](auto renaming) { showRename(page, std::move(renaming)); },
      .leftOut =
          [&page] {
            const auto& filter = page.browser().model().filter();
            return luciole::NamesLeftOut{.hidden = !filter.showHidden, .backups = !filter.showBackups};
          },
      .mayOpen = [&page] { return page.editorMayOpen(); },
      .wrapChosen = std::move(wrapChosen),
  });
}

PageEditing pageEditing(luciole::PreviewEditController& editor) {
  return {
      .textFocused = [&editor] { return editor.textFocused(); },
      .key = [&editor](const KeyboardEvent& event) { return editor.key(keyData(event)); },
      .keeps = [&editor](const KeyboardEvent& event, bool popup) { return editor.keeps(keyData(event), popup); },
      .keepsText = [&editor](const TextInputEdit& edit) { return editor.keepsText(edit); },
      .stay = [&editor] { editor.stay(); },
      .heard = [&editor] { editor.heard(); },
      .lags = [&editor] { return editor.lags(); },
      .refocus = [&editor] { editor.refocus(); },
      .awaits = [&editor](const luciole::Location& file) { return editor.awaits(file); },
      .missing = [&editor](const luciole::Location& file) { return editor.missing(file); },
      .unsaved = [&editor] { return editor.unsaved(); },
      .saving = [&editor] { return editor.saving(); },
      .leave = [&editor](std::function<void()> resume) { return editor.leave(std::move(resume)); },
      .keepQuestion = [&editor] { editor.keepQuestion(); },
  };
}
