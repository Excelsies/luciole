#include "app/drive_removal.h"
#include "app/operation_hub.h"
#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "app/page/sidebar_controller.h"
#include "config/settings.h"
#include "fs/drive_monitor.h"
#include "i18n/i18n.h"
#include "ui/browser/places_sidebar.h"
#include "ui/builders.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"
#include "wayland/popup_surface.h"

#include <algorithm>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {
  // One full sentence per removal kind and cause, so translations never splice a verb into a sentence.
  std::string
  driveRemovalError(luciole::DriveRemoval removal, const luciole::DriveRemoveResult& result, const std::string& users) {
    using enum luciole::DriveRemoval;
    if (!result.busy) {
      return removal == Eject ? i18n::tr("app.sidebar-controller.could-not-eject-drive", "error", result.error)
          : removal == PowerOff
          ? i18n::tr("app.sidebar-controller.could-not-safely-remove-drive", "error", result.error)
          : i18n::tr("app.sidebar-controller.could-not-unmount-drive", "error", result.error);
    }
    if (users.empty()) {
      return removal == Eject   ? i18n::tr("app.sidebar-controller.could-not-eject-drive-files")
          : removal == PowerOff ? i18n::tr("app.sidebar-controller.could-not-safely-remove-drive-files")
                                : i18n::tr("app.sidebar-controller.could-not-unmount-drive-files");
    }
    return removal == Eject   ? i18n::tr("app.sidebar-controller.could-not-eject-drive-it", "users", users)
        : removal == PowerOff ? i18n::tr("app.sidebar-controller.could-not-safely-remove-drive-it", "users", users)
                              : i18n::tr("app.sidebar-controller.could-not-unmount-drive-it", "users", users);
  }
} // namespace

// Removing a drive from the sidebar: the removal is confirmed, unsaved edits of its files are asked about, then the
// panes leave it, the removal is prepared and the drive is unmounted, ejected or powered off.

void SidebarController::removeDrive(const std::string& key) {
  const auto* drive = m_drives.find(key);
  if (drive == nullptr
      || !drive->root
      || drive->removal == luciole::DriveRemoval::None
      || m_removingDrive
      || m_page.activePopup().kind() == ActivePopup::Kind::DriveRemoval) {
    return;
  }
  if (!m_page.settings().confirmDriveRemoval) {
    beginDriveRemoval(*drive);
    return;
  }
  if (!m_page.popupAvailable()) {
    return;
  }
  const auto closed = std::make_shared<bool>(false);
  const auto dismiss = [this] { m_page.dismissPopup(); };
  Button* cancel = nullptr;
  Label* title = nullptr;
  auto root = ui::column(
      {.align = FlexAlign::Stretch},
      luciole::dialogHeader(
          i18n::tr(
              "app.sidebar-controller.remove-drive-title", "action", luciole::driveRemovalLabel(drive->removal), "name",
              drive->label
          ),
          "player-eject", dismiss, &title
      ),
      ui::label(
          {.text = i18n::tr("app.sidebar-controller.files-on-this-drive-will-no"),
           .maxWidth = m_page.dialogWidth(DialogWidth::Small) - 24.0F,
           .maxLines = 4}
      ),
      ui::row(
          {.justify = FlexJustify::End, .gap = Style::spaceSm},
          ui::button(
              {.out = &cancel, .text = i18n::tr("common.cancel"), .variant = ButtonVariant::Default, .onClick = dismiss}
          ),
          ui::button(
              {.text = std::string(luciole::driveRemovalLabel(drive->removal)),
               .variant = ButtonVariant::Primary,
               .onClick = [this, selected = *drive, closed] {
                 if (std::exchange(*closed, true)) {
                   return;
                 }
                 m_page.dismissPopup();
                 beginDriveRemoval(selected);
               }}
          )
      )
  );
  title->setUseMarkup(false);
  title->setMaxLines(2);
  title->setEllipsize(TextEllipsize::Middle);
  luciole::applyDialogStyle(*root);
  m_page.showDialog(std::move(root), DialogWidth::Small);
  if (m_page.popupSurface()) {
    m_page.activePopup().bind(ActivePopup::Kind::DriveRemoval, [closed] { *closed = true; });
    m_page.popupDispatcher().setFocus(cancel->inputArea());
  }
}

void SidebarController::beginDriveRemoval(const luciole::Drive& selected) {
  const auto* drive = m_drives.find(selected.key);
  if (m_removingDrive) {
    return;
  }
  if (!drive
      || !drive->root
      || drive->root != selected.root
      || drive->removal != selected.removal
      || drive->label != selected.label) {
    m_page.actionError(i18n::tr("app.sidebar-controller.this-drive-changed-or-is-no"));
    return;
  }
  const auto key = selected.key;
  const auto root = *drive->root;
  const auto removal = drive->removal;
  m_removingDrive = true;
  // Unsaved edits of the drive's files are asked about first, while a Save can still reach the drive.
  m_page.jobs().leaveDriveThen(
      root,
      [this, key, root, removal, lifetime = std::weak_ptr(m_lifetime)] {
        if (!lifetime.expired()) {
          m_page.jobs().leaveDrive(root);
          removeDriveWithoutAsking(key, root, removal);
        }
      },
      [this, lifetime = std::weak_ptr(m_lifetime)](luciole::CloseGate::Abandon reason) {
        if (lifetime.expired()) {
          return;
        }
        m_removingDrive = false;
        // A page that kept its changes has said why (its failed save, or the question was closed on purpose).
        if (reason == luciole::CloseGate::Abandon::Busy) {
          m_page.actionError(i18n::tr("app.sidebar-drive-removal.answer-open-question-first"));
        }
      }
  );
}

void SidebarController::removeDriveWithoutAsking(
    const std::string& key, const luciole::Location& root, luciole::DriveRemoval removal
) {
  removeDriveAfterPreparation(
      [this, root, lifetime = std::weak_ptr(m_lifetime)](auto done) {
        if (lifetime.expired()) {
          done(
              luciole::FileError{
                  luciole::FileErrorKind::Cancelled, i18n::tr("app.sidebar-controller.drive-removal-cancelled")
              }
          );
          return;
        }
        m_page.jobs().prepareDriveRemoval(root, std::move(done));
      },
      [this, root, lifetime = std::weak_ptr(m_lifetime)] {
        return lifetime.expired() || m_page.jobs().removalReady(root);
      },
      [this, key, root, lifetime = std::weak_ptr(m_lifetime)](auto done) {
        if (lifetime.expired()) {
          done({.error = i18n::tr("app.sidebar-controller.drive-removal-cancelled"), .busy = false, .blockers = {}});
          return;
        }
        const auto* current = m_drives.find(key);
        if (!current || current->root != root) {
          done({.error = i18n::tr("app.sidebar-controller.this-drive-can-no-longer"), .busy = false, .blockers = {}});
          return;
        }
        m_drives.remove(key, std::move(done));
      },
      [this, removal, lifetime = std::weak_ptr(m_lifetime)](const luciole::DriveRemoveResult& result) {
        if (lifetime.expired()) {
          return;
        }
        m_removingDrive = false;
        if (result.cancelled || result.error.empty()) {
          return;
        }
        if (!result.busy) {
          m_page.actionError(driveRemovalError(removal, result, {}));
          return;
        }
        // Name who keeps it busy; for this process, its running file jobs say more than its name.
        std::vector<std::string> users;
        for (const auto& blocker : result.blockers) {
          if (blocker.pid == getpid()) {
            const auto jobs = m_page.runningJobTitles();
            users.insert(users.end(), jobs.begin(), jobs.end());
            if (jobs.empty()) {
              users.emplace_back("Luciole"); // check-i18n:ignore-line
            }
          } else {
            users.push_back(blocker.name);
          }
        }
        std::ranges::sort(users);
        users.erase(std::ranges::unique(users).begin(), users.end());
        std::string names;
        for (std::size_t i = 0; i + 1 < users.size(); ++i) {
          names += i == 0 ? "" : ", ";
          names += users[i];
        }
        if (users.size() > 1) {
          names = i18n::tr("app.sidebar-controller.names-and-last", "names", names, "last", users.back());
        } else if (!users.empty()) {
          names = users.front();
        }
        m_page.actionError(driveRemovalError(removal, result, names));
      }
  );
}
