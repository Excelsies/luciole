#include "app/page/workbench_controller.h"

#include "app/page/page_context.h"
#include "app/page/preview_controller.h"
#include "app/page/workbench_open.h"
#include "app/page/workbench_preview.h"
#include "app/page/workbench_session.h"
#include "app/workspace_command.h"
#include "browser/browser_controller.h"
#include "browser/workbench_services.h"
#include "config/keybinds.h"
#include "config/view_preference_writer.h"
#include "config/visit_service.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "fs/location_within.h"
#include "platform/desktop_integration.h"
#include "render/scene/input_dispatcher.h"
#include "ui/browser/file_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/palette.h"
#include "ui/workbench/pane_shell.h"
#include "ui/workbench/row_zoom.h"
#include "ui/workbench/workbench_chrome.h"
#include "ui/workbench/workbench_preferences.h"
#include "wayland/wayland_seat.h"
#include "workbench/pane_layout.h"

#include <algorithm>
#include <cstddef>
#include <linux/input-event-codes.h>
#include <utility>

namespace {
  using luciole::Location;

  // `node` is `ancestor` or lies below it; the walk is bounded by the depth of the scene.
  bool inside(const Node* node, const Node& ancestor) {
    for (; node != nullptr; node = node->parent()) {
      if (node == &ancestor) {
        return true;
      }
    }
    return false;
  }

  // Keys the instrument, Jump ahead, the strips and the dividers take while they have focus.
  bool viewKey(const KeyboardEvent& event) {
    if ((event.modifiers & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) != 0) {
      return false;
    }
    const auto sym = event.sym;
    return KeySymbol::isLeft(sym)
        || KeySymbol::isRight(sym)
        || KeySymbol::isUp(sym)
        || KeySymbol::isDown(sym)
        || KeySymbol::isHome(sym)
        || KeySymbol::isEnd(sym)
        || KeySymbol::isPageUp(sym)
        || KeySymbol::isPageDown(sym)
        || KeySymbol::isEnterOrSpace(sym)
        || KeySymbol::isBackspace(sym)
        || event.utf32 == '+'
        || event.utf32 == '='
        || event.utf32 == '-';
  }
} // namespace

WorkbenchController::WorkbenchController(
    PageContext& page, MenuController& menus, PreviewController& preview, luciole::FileViewAdapter& list,
    luciole::FileIconCache& icons, luciole::VisitService& visits, luciole::ViewPreferenceWriter& preferences,
    Hooks hooks
)
    : m_page(page), m_menus(menus), m_preview(preview), m_list(list), m_icons(icons), m_visits(visits),
      m_preferences(preferences), m_hooks(std::move(hooks)), m_sizes(
                                                                 list,
                                                                 {.rebind =
                                                                      [this](std::size_t index) {
                                                                        if (auto* grid = m_page.fileList()) {
                                                                          grid->notifyItemChanged(index);
                                                                        }
                                                                      },
                                                                  .frameNeeded = [this] { frameNeeded(); }}
                                                             ),
      m_reach(page.browser()), m_frame([this] { m_page.surface().requestUpdateOnly(); }) {}

WorkbenchController::~WorkbenchController() = default;

void WorkbenchController::load(const luciole::BrowserSettings& settings) { m_settings = settings; }

void WorkbenchController::setServices(luciole::WorkbenchServices& services) {
  m_services = &services;
  m_listed = std::make_unique<luciole::ListedFolderSizes>(
      services.measureCache(), [this] { m_page.browser().forgetFolderSizes(); },
      [this](const luciole::Location& folder, std::chrono::steady_clock::duration took, bool stale) {
        m_reach.listWalkEnded(folder, took, stale);
      }
  );
  m_reach.setListMeasure([this] { m_listed->remeasure(nullptr); });
}

// The Size cells of a List, the Size sort of any view and the Workbench's list answer from the walk of the listed
// folder. It is held in every one of those views, so a switch between them leaves no gap that cancels the walk.
void WorkbenchController::syncListedSizes(const luciole::Location* entering) {
  if (!m_listed) {
    return;
  }
  const auto& browser = m_page.browser();
  const auto mode = m_page.viewMode();
  const bool asked = m_settings.calculateFolderSizes
      && (mode == luciole::ViewMode::List
          || mode == luciole::ViewMode::Workbench
          || browser.model().sort().field == luciole::SortField::Size);
  const auto& shown = browser.model().snapshot().location;
  m_listed->sync(entering != nullptr ? entering : (shown ? &*shown : nullptr), asked);
}

void WorkbenchController::onFrame() {
  m_frame.clear();
  if (const auto& folder = m_page.browser().model().snapshot().location; folder && folder != m_visited) {
    m_trail.visit(*folder);
    m_visited = folder;
  }
  syncListedSizes();
  m_reach.setSuspended(m_page.viewMode() == luciole::ViewMode::Miller);
  m_reach.frame();
  const auto mode = m_page.viewMode();
  const bool wanted =
      m_page.viewMode() == luciole::ViewMode::Workbench && m_services != nullptr && m_page.fileList() != nullptr;
  if (wanted && !m_session) {
    mount();
  } else if (!wanted && m_session) {
    unmount();
    if (m_page.active() && m_page.dispatcher().focusedArea() == nullptr) {
      m_page.focusFileList(); // the focused part went with the view
    }
  }
  if (std::exchange(m_reachMode, mode) != mode && mode == luciole::ViewMode::List) {
    m_reach.viewShown(); // after the Workbench is gone, so the List's own walk is the one asked for
  }
  if (!m_session) {
    return;
  }
  const auto feed = luciole::workbenchFeed(m_page.browser());
  auto choices = luciole::workbenchChoices(m_settings, feed.showHidden, feed.showBackups);
  m_session->update(feed, choices);
  m_columnPreview->setPreviewSize(luciole::workbenchPreviewSize(m_settings.workbench));
  m_columnPreview->setAudioVisual(luciole::audioVisualChoice(m_settings.workbench));
  m_columnPreview->setMediaLoop(m_settings.workbench.mediaLoop);
  applyTextChoices();
  changes().setSideBySide(m_settings.workbench.diffView == luciole::WorkbenchDiffView::SideBySide);
  m_columnPreview->setOpenAsArchive(m_settings.openAsArchive);
  m_columnPreview->setTimeFormat(m_settings.presentation.timeFormat);
  m_columnPreview->update();
  m_previewFocus->update();
  m_sizes.refresh();
  restAt();
}

void WorkbenchController::remeasure() {
  if (m_listed) {
    m_listed->remeasure(m_session ? &m_session->model() : nullptr);
  }
}

void WorkbenchController::close() {
  if (m_session) {
    unmount();
  }
}

void WorkbenchController::applyGeometry() {
  auto geometry = luciole::workbenchGeometry(m_settings.workbench);
  auto& view = m_session->view();
  geometry.panes.expanded = view.shell().state().expanded; // settings keep no expanded flag
  view.setGeometry(geometry);
}

void WorkbenchController::applySettings(
    const luciole::BrowserSettings& before, const luciole::BrowserSettings& settings, bool force
) {
  const bool geometry =
      force || luciole::workbenchGeometry(before.workbench) != luciole::workbenchGeometry(settings.workbench);
  m_settings = settings;
  if (m_session && geometry) {
    applyGeometry();
  }
  if (m_session) {
    m_session->view().setFileTooltips(settings.showFileTooltips);
    applyTextChoices(); // also while no frame of this page is drawn
  }
}

void WorkbenchController::applyTextChoices() {
  editor().setUsesEngine(m_settings.workbench.incantEditor);
  editor().setCompletesWhileTyping(m_settings.workbench.completeWhileTyping);
  editor().setFormatters(m_settings.workbench.formatters);
  editor().setMarksChanges(m_settings.workbench.showChanges);
  editor().setWraps(m_settings.workbench.wrapText, m_settings.workbench.wrapCode);
  changes().setOn(m_settings.workbench.showChanges);
}

void WorkbenchController::chooseWrap(bool prose, bool on) {
  (prose ? m_settings.workbench.wrapText : m_settings.workbench.wrapCode) = on;
  m_preferences.submit(
      {{prose ? luciole::BrowserPreference::WorkbenchWrapText : luciole::BrowserPreference::WorkbenchWrapCode, on}}
  );
}

void WorkbenchController::visitsChanged() {
  if (m_session) {
    m_session->model().setVisits([&visits = m_visits](const Location& folder) { return visits.visitsUnder(folder); });
  }
}

void WorkbenchController::saveGeometry(const luciole::WorkbenchGeometry& geometry) {
  const auto after = luciole::withWorkbenchGeometry(m_settings.workbench, geometry);
  const auto edits = luciole::workbenchGeometryEdits(m_settings.workbench, after);
  m_settings.workbench = after;
  if (!edits.empty()) {
    m_preferences.submit(edits);
  }
}

void WorkbenchController::go(const luciole::WorkbenchEntryRequest& request) {
  if (request.button == BTN_MIDDLE) {
    openInNewTab(request.location, request.modifiers);
    return;
  }
  m_page.opensFolder();
  m_page.browser().open(request.location);
}

void WorkbenchController::select(const luciole::WorkbenchEntryRequest& request) {
  if (request.button == BTN_MIDDLE) {
    return;
  }
  auto& browser = m_page.browser();
  auto& model = browser.model();
  if (const auto id = luciole::rowOf(model, request.location); id && model.select(*id)) {
    if (auto* list = m_page.fileList(); list != nullptr) {
      if (const auto index = luciole::rowIndexOf(model, request.location)) {
        list->scrollToIndex(*index);
      }
    }
    m_page.goToList();
    m_page.requestSync();
    return;
  }
  // An entry deeper than the folder: its own folder opens with it selected.
  if (const auto parent = request.location.parent()) {
    m_page.opensFolder();
    browser.open(*parent);
    m_page.revealOnReload({request.location});
  }
}

void WorkbenchController::openInNewTab(const Location& location, std::uint32_t modifiers) {
  const auto command = (modifiers & KeyMod::Shift) != 0
      ? (m_page.settings().switchToNewTab ? WorkspaceCommand::NewBackgroundTab : WorkspaceCommand::NewTab)
      : WorkspaceCommand::OpenTab;
  m_page.requestWorkspace(command, location, std::nullopt);
}

void WorkbenchController::markList(const std::optional<Location>& location) {
  const auto id = location ? luciole::rowOf(m_page.browser().model(), *location) : std::nullopt;
  const auto previous = m_list.linkedEntry();
  if (id == previous) {
    return;
  }
  m_list.setLinkedEntry(id);
  rebindRow(previous);
  rebindRow(id);
}

void WorkbenchController::rebindRow(std::optional<luciole::EntryId> id) {
  auto* list = m_page.fileList();
  if (!id || list == nullptr) {
    return;
  }
  m_list.rebindRow(*id, [list](std::size_t index) { list->notifyItemChanged(index); });
}

void WorkbenchController::pointer(const PointerEvent& event, float x, float y) {
  using Type = PointerEvent::Type;
  if (event.type == Type::Motion || event.type == Type::Enter) {
    pointList(ScenePoint{.x = x, .y = y});
  } else if (event.type == Type::Leave) {
    pointList(std::nullopt);
  }
}

bool WorkbenchController::previewWheel(const PointerEvent& event, float x, float y) {
  return m_columnPreview
      && m_hooks.modifiers() == KeyMod::Ctrl
      && m_columnPreview->wheelSize(x, y, event.axis, event.axisValue120, event.axisDiscrete, event.axisValue);
}

void WorkbenchController::setListIconSize(int size) {
  m_listIcon = size;
  if (m_session) {
    luciole::setRowListIconSize(m_session->view(), size);
  }
}

bool WorkbenchController::overRowList(float x, float y) const {
  if (!m_session) {
    return false;
  }
  const auto* list = m_page.fileList();
  return luciole::overRowList(m_session->view(), list != nullptr && m_session->shows(*list) ? list : nullptr, x, y);
}

void WorkbenchController::pointerLeft() { pointList(std::nullopt); }

bool WorkbenchController::coversFilePane() const { return m_session && !m_session->showsPane(); }

void WorkbenchController::pointList(std::optional<ScenePoint> at) {
  if (!m_session) {
    return;
  }
  auto& state = m_session->state();
  const auto serial = state.serial();
  const auto now = luciole::WorkbenchState::Clock::now();
  auto* list = m_page.fileList();
  const bool over = at && list != nullptr && m_session->shows(*list) && list->containsScenePoint(at->x, at->y);
  if (over) {
    const auto row = luciole::listEntryAt(m_page.browser().model(), *list, at->x, at->y);
    state.pointerInList(row, at->x, at->y, now);
    if (row) {
      state.hover(luciole::WorkbenchPane::List, *row);
    } else {
      state.unhover(luciole::WorkbenchPane::List);
    }
    m_pointerInList = true;
  } else if (m_pointerInList) {
    m_pointerInList = false;
    state.pointerLeft(now);
    state.unhover(luciole::WorkbenchPane::List);
  }
  restAt();
  if (state.serial() != serial) {
    frameNeeded();
  }
}

bool WorkbenchController::key(const KeyboardEvent& event) {
  if (!event.pressed || event.preedit) {
    return false;
  }
  if (luciole::takesPreviewKey(m_page.viewMode(), event.sym, event.modifiers)) {
    return true; // no docked preview to show or hide, and no preference to change
  }
  if (!m_session) {
    return false;
  }
  // Selecting and copying the previewed text belong to it while it has the keyboard, ahead of the page's file copy.
  if (auto* text = dynamic_cast<TextTileView*>(m_session->previewSlot().content());
      text != nullptr && text->takeKey(event.sym, event.modifiers)) {
    frameNeeded();
    return true;
  }
  if (changes().key(
          {.sym = event.sym, .utf32 = event.utf32, .modifiers = event.modifiers, .pressed = true}, m_hooks.editing()
      )) {
    return true;
  }
  auto& view = m_session->view();
  auto& shell = view.shell();
  // A text field's Escape belongs to the field: it cancels the edit or closes the completions first.
  if (luciole::keybindMatches(luciole::KeybindCommand::Cancel, event.sym, event.modifiers)
      && shell.state().expanded
      && !m_hooks.editing()) {
    shell.setState(luciole::workbench::withExpanded(shell.state(), false));
    frameNeeded();
    return true;
  }
  auto* focused = m_page.dispatcher().focusedArea();
  if (!inside(focused, view) || inside(focused, m_page.filePane()) || !viewKey(event)) {
    return false;
  }
  m_page.dispatcher().keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
  frameNeeded();
  return true;
}

bool WorkbenchController::resizing() const { return m_session && m_session->view().resizing(); }

bool WorkbenchController::hidesDockedPreview() const { return m_page.viewMode() == luciole::ViewMode::Workbench; }

void WorkbenchController::placePreview() {
  if (!m_session) {
    return;
  }
  const auto& slot = m_session->previewSlot();
  const bool shown = m_page.visible() && m_session->shows(slot) && slot.width() > 0 && slot.height() > 0;
  // the slot's column divider keeps its presses on the slot's edge: the page's pane is drawn above the view
  const auto bounds = shown ? std::optional(
                                  m_session->previewInJump() ? luciole::jumpPreviewBounds(sceneRect(slot))
                                                             : luciole::previewBounds(sceneRect(slot))
                              )
                            : std::nullopt;
  m_columnPreview->place(
      *m_session, m_page.browser().model(), bounds, m_page.surface().renderTarget().renderer().renderScale()
  );
}

void WorkbenchController::hide() {
  if (m_columnPreview) {
    m_columnPreview->hide();
  }
}

void WorkbenchController::overlay(
    const std::optional<luciole::ColumnPreview::Placement>& placement, float textSize, float scale
) {
  std::optional<PreviewTarget> target;
  if (placement) {
    target = PreviewTarget{
        .entry = placement->previewed.entry,
        .bounds = placement->bounds,
        .textSize = textSize,
        .scale = scale,
    };
  }
  m_preview.setTarget(std::move(target));
}

void WorkbenchController::restAt() {
  const auto deadline = m_session ? m_session->state().deadline() : std::nullopt;
  if (deadline == m_restDeadline) {
    return;
  }
  m_restDeadline = deadline;
  if (!deadline) {
    m_restTimer.stop();
    return;
  }
  const auto delay = std::chrono::ceil<std::chrono::milliseconds>(*deadline - luciole::WorkbenchState::Clock::now());
  m_restTimer.start(std::max(delay, std::chrono::milliseconds{0}), [this] {
    m_restDeadline.reset();
    frameNeeded();
  });
}

void WorkbenchController::openFile(const luciole::Location& location) {
  std::vector<const luciole::DirectoryModel*> models{&m_page.browser().model()};
  if (m_session) {
    for (std::size_t column = 0; column < m_session->lookahead().count(); ++column) {
      models.push_back(&m_session->lookahead().model(column));
    }
  }
  luciole::openWorkbenchFile(
      location, models, m_page.choosing(),
      {.visited = [this](const luciole::Location& visited) { recordVisit(visited); },
       .launch = m_hooks.launch,
       .used = m_hooks.used,
       .browseArchive = m_hooks.browseArchive,
       .openAsArchive = m_settings.openAsArchive,
       .browseArchives = m_settings.browseArchives}
  );
}

void WorkbenchController::frameNeeded() { m_frame.request(); }
