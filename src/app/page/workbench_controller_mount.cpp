#include "app/page/dialog_dropdown.h"
#include "app/page/page_context.h"
#include "app/page/preview_controller.h"
#include "app/page/workbench_controller.h"
#include "app/page/workbench_preview.h"
#include "app/page/workbench_session.h"
#include "browser/workbench_services.h"
#include "config/view_preference_writer.h"
#include "media/media_player.h"
#include "render/scene/input_dispatcher.h"
#include "ui/browser/file_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/workbench_chrome.h"
#include "ui/workbench/workbench_preferences.h"
#include "workbench/pane_layout.h"

#include <linux/input-event-codes.h>

// Mounting the Workbench session on the page, taking it down, and wiring the view's callbacks.

using luciole::Location;

void WorkbenchController::mount() {
  m_session = std::make_unique<luciole::WorkbenchSession>(
      m_page.filePane(), m_page.fileList()->focusArea(), m_services->measureCache(), m_icons, m_hooks.modifiers
  );
  m_session->previewSlot().setPopupContext(&m_page.dialogDropdown());
  m_session->keepTabRoom(*m_page.fileList());
  m_sizes.mount(*m_session);
  m_reach.attach(
      {.model = &m_session->model(), .cache = &m_services->measureCache(), .columns = &m_session->lookahead()}
  );
  m_reach.viewShown(); // rows that changed while another view showed are read again
  m_columnPreview = std::make_unique<luciole::WorkbenchPreview>(
      m_session->previewSlot(), m_services->previewWorkers(), luciole::MediaPlayer::available(),
      luciole::WorkbenchPreview::Hooks{
          .frameNeeded = [this] { frameNeeded(); },
          .open = [this](const luciole::DirectoryEntry& entry) { openFile(entry.location()); },
          .overlay =
              [this](const auto& placement, float textSize, float scale) { overlay(placement, textSize, scale); },
          .previewSizeChosen =
              [this](int percent) {
                m_settings.workbench.previewSize = percent;
                m_preferences.submit({{luciole::BrowserPreference::WorkbenchPreviewSize, percent}});
              },
          .audioVisualChosen =
              [this](const auto& c) { m_preferences.submit(chooseAudioVisual(m_settings.workbench, c)); },
          .mediaLoopChosen = [this](bool on) { m_preferences.submit(chooseMediaLoop(m_settings.workbench, on)); },
          .modifiers = m_hooks.modifiers,
      }
  );
  m_previewFocus =
      std::make_unique<luciole::PreviewFocus>(m_page.dispatcher(), m_session->previewSlot(), *m_columnPreview, [this] {
        m_page.focusFileList();
      });
  m_columnPreview->setListTextSize(Style::fontSizeBody);
  m_columnPreview->setEditor(editor());
  m_columnPreview->setChanges(changes());
  wire();
  applyGeometry();
  auto& view = m_session->view();
  view.setTrail(&m_trail);
  view.setListTextSize(Style::fontSizeBody);
  view.setFileTooltips(m_settings.showFileTooltips);
  setListIconSize(m_listIcon);
  view.setPalette(luciole::workbenchPalette(palette));
  m_paletteConn = paletteChanged().connect([this] {
    if (m_session) {
      m_session->view().setPalette(luciole::workbenchPalette(palette));
      frameNeeded();
    }
  });
}

luciole::PreviewDiffController& WorkbenchController::changes() {
  if (!m_changes) {
    m_changes = pagePreviewDiff(m_page, m_hooks.modifiers, [this](bool sideBySide) {
      m_settings.workbench.diffView =
          sideBySide ? luciole::WorkbenchDiffView::SideBySide : luciole::WorkbenchDiffView::Inline;
      m_preferences.submit({{luciole::BrowserPreference::WorkbenchDiffView, m_settings.workbench.diffView}});
    });
  }
  return *m_changes;
}

void WorkbenchController::unmount() {
  m_paletteConn.disconnect();
  m_restTimer.stop();
  m_restDeadline.reset();
  m_pointerInList = false;
  markList(std::nullopt);
  m_preview.setTarget(std::nullopt);
  m_previewFocus.reset();
  m_columnPreview.reset();
  m_reach.attach({});
  m_sizes.unmount();
  m_session.reset();
}

void WorkbenchController::wire() {
  auto& view = m_session->view();
  view.onGo = [this](const luciole::WorkbenchEntryRequest& request) { go(request); };
  view.onSelect = [this](const luciole::WorkbenchEntryRequest& request) { select(request); };
  view.onActivate = [this](const luciole::WorkbenchEntryRequest& request) {
    if (request.button != BTN_MIDDLE) {
      openFile(request.location);
    }
  };
  view.onContextMenu = [this](const luciole::WorkbenchContextRequest& request) { contextMenu(request); };
  view.onShowMore = [this](const luciole::WorkbenchMoreRequest& request) { showMore(request); };
  view.onInstrumentChosen = [this](luciole::WorkbenchInstrument kind) {
    m_settings.workbench.instrument = kind;
    m_preferences.submit({{luciole::BrowserPreference::WorkbenchInstrument, kind}});
  };
  view.onRibbonChosen = [this](luciole::WorkbenchRibbon kind) {
    m_settings.workbench.ribbon = kind;
    m_preferences.submit({{luciole::BrowserPreference::WorkbenchRibbon, kind}});
  };
  view.onGeometry = [this](const luciole::WorkbenchGeometry& geometry) { saveGeometry(geometry); };
  view.onPreview = [this](const std::optional<luciole::LookaheadPreview>& preview) {
    if (!preview) {
      m_columnPreview->follow(std::nullopt, false); // the slot was parked: what it showed goes now
    }
    frameNeeded();
  };
  view.onListPointed = [this](const std::optional<Location>& location) { markList(location); };
  view.onFocus = [this](InputArea* area) {
    if (area != nullptr && m_page.active()) {
      m_page.dispatcher().setFocus(area);
    }
  };
  view.onFrameNeeded = [this] { frameNeeded(); };
  m_session->model().setChangedCallback([this] { frameNeeded(); });
  m_session->lookahead().setChangedCallback([this] { frameNeeded(); });
  visitsChanged();
}
