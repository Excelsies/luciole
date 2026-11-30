#include "app/drive_removal.h"
#include "app/operation_hub.h"
#include "app/page/active_popup.h"
#include "app/page/page_context.h"
#include "app/page/sidebar_controller.h"
#include "config/settings.h"
#include "fs/drive_monitor.h"
#include "ui/browser/places_sidebar.h"
#include "ui/builders.h"
#include "ui/dialogs/dialog_chrome.h"
#include "ui/palette.h"
#include "wayland/popup_surface.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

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
          std::format("{} “{}”?", luciole::driveRemovalLabel(drive->removal), drive->label), "player-eject", dismiss,
          &title
      ),
      ui::label(
          {.text = "Files on this drive will no longer be available.",
           .maxWidth = m_page.dialogWidth(DialogWidth::Small) - 24.0F,
           .maxLines = 4}
      ),
      ui::row(
          {.justify = FlexJustify::End, .gap = Style::spaceSm},
          ui::button({.out = &cancel, .text = "Cancel", .variant = ButtonVariant::Default, .onClick = dismiss}),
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
    m_page.actionError("This drive changed or is no longer available. Try again.");
    return;
  }
  const auto key = selected.key;
  const auto root = *drive->root;
  auto verb = std::string(luciole::driveRemovalLabel(drive->removal));
  std::ranges::transform(verb, verb.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  m_removingDrive = true;
  // Unsaved edits of the drive's files are asked about first, while a Save can still reach the drive.
  m_page.jobs().leaveDriveThen(
      root,
      [this, key, root, verb = std::move(verb), lifetime = std::weak_ptr(m_lifetime)] mutable {
        if (!lifetime.expired()) {
          m_page.jobs().leaveDrive(root);
          removeDriveWithoutAsking(key, root, std::move(verb));
        }
      },
      [this, lifetime = std::weak_ptr(m_lifetime)](luciole::CloseGate::Abandon reason) {
        if (lifetime.expired()) {
          return;
        }
        m_removingDrive = false;
        // A page that kept its changes has said why (its failed save, or the question was closed on purpose).
        if (reason == luciole::CloseGate::Abandon::Busy) {
          m_page.actionError("Answer the open question first, then try again.");
        }
      }
  );
}

void SidebarController::removeDriveWithoutAsking(
    const std::string& key, const luciole::Location& root, std::string verb
) {
  removeDriveAfterPreparation(
      [this, root, lifetime = std::weak_ptr(m_lifetime)](auto done) {
        if (lifetime.expired()) {
          done(luciole::FileError{luciole::FileErrorKind::Cancelled, "Drive removal cancelled."});
          return;
        }
        m_page.jobs().prepareDriveRemoval(root, std::move(done));
      },
      [this, root, lifetime = std::weak_ptr(m_lifetime)] {
        return lifetime.expired() || m_page.jobs().removalReady(root);
      },
      [this, key, root, lifetime = std::weak_ptr(m_lifetime)](auto done) {
        if (lifetime.expired()) {
          done({.error = "Drive removal cancelled.", .busy = false, .blockers = {}});
          return;
        }
        const auto* current = m_drives.find(key);
        if (!current || current->root != root) {
          done({.error = "This drive can no longer be removed.", .busy = false, .blockers = {}});
          return;
        }
        m_drives.remove(key, std::move(done));
      },
      [this, verb = std::move(verb), lifetime = std::weak_ptr(m_lifetime)](luciole::DriveRemoveResult result) {
        if (lifetime.expired()) {
          return;
        }
        m_removingDrive = false;
        if (result.cancelled || result.error.empty()) {
          return;
        }
        if (!result.busy) {
          m_page.actionError(std::format("Could not {} the drive: {}", verb, result.error));
          return;
        }
        // Name who keeps it busy; for this process, its running file jobs say more than its name.
        std::vector<std::string> users;
        for (const auto& blocker : result.blockers) {
          if (blocker.pid == getpid()) {
            const auto jobs = m_page.runningJobTitles();
            users.insert(users.end(), jobs.begin(), jobs.end());
            if (jobs.empty()) {
              users.emplace_back("Luciole");
            }
          } else {
            users.push_back(blocker.name);
          }
        }
        std::ranges::sort(users);
        users.erase(std::ranges::unique(users).begin(), users.end());
        std::string names;
        for (std::size_t i = 0; i < users.size(); ++i) {
          names += i == 0 ? "" : (i + 1 == users.size() ? " and " : ", ");
          names += users[i];
        }
        m_page.actionError(
            names.empty() ? std::format("Could not {} the drive: files on it are still open.", verb)
                          : std::format("Could not {} the drive: it is in use by {}.", verb, names)
        );
      }
  );
}
