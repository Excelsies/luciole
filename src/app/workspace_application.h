#pragma once

#include "app/application.h"
#include "app/close_gate.h"
#include "app/file_chooser_session.h"
#include "app/file_manager_service.h"
#include "app/instance_service.h"
#include "app/operation_hub.h"
#include "app/page/browser_page.h"
#include "app/palette_watcher.h"
#include "app/window_move_gesture.h"
#include "browser/tab_workspace.h"
#include "browser/workbench_services.h"
#include "config/state_store.h"
#include "config/text_places.h"
#include "config/visit_service.h"
#include "core/timer_manager.h"
#include "fs/recent_files.h"
#include "imaging/text_tile_service.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/controls/pane_divider_focus.h"
#include "ui/palette.h"

#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

// Set by SIGHUP, SIGINT, SIGTERM and Ctrl+Q; every window closes and the main loop stops once it is non-zero.
extern volatile std::sig_atomic_t g_stopRequested;

class WorkspaceApplication {
  static constexpr std::size_t pageLimit = 64;
  struct TabBar {
    ScrollView* scroll = nullptr;
    Button* newTabButton = nullptr;
    std::vector<std::pair<luciole::TabId, Button*>> buttons;
    std::map<luciole::TabId, std::pair<Button*, ColorRole>> closeButtons;
    luciole::TabId selected = 0;
    float revealedWidth = 0;
    std::vector<std::pair<luciole::TabId, std::string>> labels;
  };
  struct Host {
    luciole::WindowId id;
    luciole::WindowSurface surface;
    std::string pendingActivationToken;
    std::unique_ptr<Node> root;
    // The root paints the one window background behind every area, so no seam or corner shows through.
    Flex* background = nullptr;
    double backgroundOpacity = -1.0;
    std::unique_ptr<Node> toolbar;
    Node* toolbarNode = nullptr;
    Flex* strip = nullptr;
    std::array<TabBar, 2> bars;
    bool refreshStrip = true;
    Flex* stripActions = nullptr;
    Button* splitButton = nullptr;
    InputArea* divider = nullptr;
    InputArea* previewDivider = nullptr;
    Box* previewResizeLine = nullptr;
    Box* activePaneBar = nullptr;
    Box* dialogBackdrop = nullptr;
    // The window's only scene input: tab strip, chrome and every mounted page share it.
    InputDispatcher dispatcher;
    // Gives the focus back to what had it when a divider press ends.
    PaneDividerFocus dividerFocus{dispatcher};
    // Page that took the last pointer event outside the tab strip, 0 for the strip; a held button stays with it.
    luciole::TabId pointerPage = 0;
    TooltipPresenter* tooltip = nullptr;
    // The title last sent to the compositor; browser windows start as "Luciole".
    std::string title = "Luciole";
    std::vector<luciole::TabId> mounted;
    luciole::TabId chromeOwner = 0;
    std::optional<luciole::TabId> pressedTab;
    float pressX = 0, pressY = 0;
    // Where the press landed inside the pressed tab, so its dragged copy keeps that point under the pointer.
    float grabX = 0, grabY = 0;
    // A dragged tab's copy that follows the pointer, and the marker where it will land.
    Flex* tabGhost = nullptr;
    Label* tabGhostLabel = nullptr;
    Box* tabDropMarker = nullptr;
    // Scrolls the tab bar while a dragged tab or hovered pointer is held near either end of it.
    Timer tabEdgeScroll;
    Timer tabHoverDelay;
    int tabHoverDirection = 0;
    // A left press on empty tab strip, until it becomes a window move.
    WindowMoveGesture stripMove;
    // The xdg_toplevel resize edges under the pointer while it rests on the window's resize border, 0 elsewhere.
    std::uint32_t resizeEdges = 0;
    bool tabDrag = false, resizing = false, closed = false;
    bool visibleOnOutput = true;
    bool decorated = false;
    bool stripVisible = true;
    bool paneTabs = false;
    float pointerX = 0, pointerY = 0;
    float resizeStart = 0.5F;
    std::optional<int> previewDragWidth;
    LayoutRect browsingBounds{};
    // A FileChooser window: one tab, no workspace commands, never saved. Its footer waits in `pendingFooter` until
    // the window's scene root exists. Last member: it goes before the scene its footer pointers point into.
    Node* chooserFooter = nullptr;
    std::unique_ptr<Node> pendingFooter;
    std::unique_ptr<FileChooserSession> chooser;
    Host(luciole::WindowId value, WaylandConnection& connection) : id(value), surface(connection) {}
  };

public:
  WorkspaceApplication(
      WaylandConnection& connection, RenderContext& renderer, TextInputService& input,
      luciole::WaylandTextClipboard& clipboard, luciole::BrowserSettings settings, luciole::StartupMode mode
  );
  SharedTextureCache& imageTextures();

  ~WorkspaceApplication();
  // An initial or forwarded launch opens a tab per location and requests focus with the launch's token.
  void open(const luciole::InstanceRequest& request);
  // FileManager1 request: one new window, one tab per folder; items are selected in their parent.
  void show(const luciole::FileManagerRequest& request);
  // FileChooser portal request: one chooser window that answers `call`.
  void choose(luciole::FileChooserRequest request, const std::shared_ptr<luciole::FileChooserCall>& call);
  bool hasWindows() const;
  void focus(wl_surface* surface, bool entered);
  void outputChanged(wl_output* output);
  void iconsChanged();
  // The system font changed (already applied to the renderer): lays every window out again.
  void fontChanged();
  // Sleep can lose the pixels of a surface's buffers: draws every window and popup whole again.
  void repaintAfterWake();
  bool running();
  void displayLost();
  void keyboard(const KeyboardEvent& event);
  void pointer(const PointerEvent& event);
  // The page the keys of the window used last go to, or none.
  BrowserPage* focusedPage() const;

private:
  void clearExternalDrops();
  static void dispatch(InputDispatcher& dispatcher, const PointerEvent& event);
  // `page` gets the pointer, 0 for the tab strip; the mounted page that had it hears that it left.
  void pointTo(Host& host, luciole::TabId page);
  luciole::WindowId newWindow(std::unique_ptr<FileChooserSession> chooser = nullptr);
  // Whether a new page's first folder is a visit. Reopened is a restored tab or a copy of a folder already shown.
  enum class PageOpening : std::uint8_t { Entered, Reopened };
  // A detached tab already owns its page and can skip the capacity check in newWindow().
  luciole::WindowId createNativeWindow(std::unique_ptr<FileChooserSession> chooser = nullptr);
  // The window external opens reuse in single-window mode: the focused one, else the first browser window.
  luciole::WindowId browsingWindow(bool includeClosing = false) const;
  enum class PageSource { Folder, Launch, Duplicate };
  luciole::TabId newTab(
      luciole::WindowId window, std::optional<luciole::Location> location, PageSource source = PageSource::Folder,
      luciole::TabId origin = 0, bool activate = true, PageOpening opening = PageOpening::Entered
  );
  luciole::TabId newPane(
      luciole::WindowId window, std::optional<luciole::Location> location, PageSource source = PageSource::Folder,
      PageOpening opening = PageOpening::Entered
  );
  luciole::TabId createPage(
      luciole::WindowId window, luciole::TabId id, std::optional<luciole::Location> location, luciole::TabId previous,
      PageSource source, PageOpening opening
  );
  void select(luciole::WindowId window, luciole::TabId tab);
  // The user goes to another tab, and to its file list unless the editor had the focus there.
  void goTo(luciole::WindowId window, luciole::TabId tab);
  void defer(
      luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command,
      std::optional<luciole::Location> location = std::nullopt
  );
  void execute(
      luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command,
      const std::optional<luciole::Location>& destination
  );
  void releaseChrome(Host& host);
  std::optional<luciole::SavedWindow> savedWindow(luciole::WindowId window) const;
  bool restoreLastWindow(luciole::WindowId window);
  void sessionChanged(luciole::WindowId window);
  void saveWindow(luciole::WindowId window);
  void cancelSessionSave();
  void saveFinalSession(luciole::WindowId window);
  // Tracks the pointer on the resize border of a window Luciole decorates; a left press there resizes the window.
  // True when it consumed the event.
  bool resizeBorderPointer(Host& host, BrowserPage& active, const PointerEvent& event);
  // A pending move from an empty tab strip press; true when it consumed the event.
  bool stripMovePointer(Host& host, const PointerEvent& event);
  // Motion and release of a press held on a tab: reorders it, or detaches it into a new window. True when handled.
  bool tabDragPointer(Host& host, const PointerEvent& event, float x, float y);
  static TabBar* barAt(Host& host, float x, float y);
  static TabBar* dragBar(Host& host);
  std::optional<std::pair<luciole::Location, LayoutRect>>
  tabDestination(Host& host, float x, float y, luciole::TabId source = 0) const;
  // The position a dropped tab takes among the target pane's tabs.
  static std::size_t tabDropIndex(const TabBar& bar, luciole::TabId tab, float x);
  // True when a tab of `host` dropped at `y` opens in a new window rather than moving within the strip.
  bool tabDetaches(const Host& host, float y) const;
  // How far the tab bar scrolls per step while a dragged tab or hovered pointer is held near its ends; 0 elsewhere.
  float tabEdgeScrollSpeed(Host& host) const;
  // Starts or stops scrolling the tab bar for the dragged tab's or the resting pointer's position.
  void updateTabEdgeScroll(Host& host);
  // Starts the dwell timer for edge-hover scrolling.
  void updateTabHoverScroll(Host& host);
  // Cancels pending dwell delay or active edge-hover scroll.
  void cancelTabHoverScroll(Host& host);
  // Handles pointer events over the tab strip. Returns true when consumed.
  bool stripPointer(Host& host, const PointerEvent& event, float x, float y);
  // Adds the dragged tab's copy and its drop marker to the window's scene.
  static void buildTabDrag(Host& host);
  // Shows the dragged tab's copy under the pointer and, while it would reorder, the marker where it lands.
  void layoutTabDrag(Host& host, Renderer& renderer) const;
  void tabMenu(Host& host, luciole::TabId tab, float x, float y, std::uint32_t serial);
  static Button::ButtonPalette closeTabPalette(ColorRole foreground);
  void rebuildStrip(Host& host, const luciole::TabWindow& window);
  void rebuildBar(Host& host, TabBar& bar, const luciole::TabPane& pane);
  void layoutBars(Host& host, Renderer& renderer, const luciole::TabWindow& window) const;
  // With browser.show_folder_in_title, names the window after its active pane's tab label; otherwise "Luciole".
  // FileChooser windows keep the title their request asked for.
  void syncWindowTitle(Host& host);
  void syncTooltip(Host& host);
  // The window dispatcher's focus moved: the pages hear it and the pane that holds it becomes the active one.
  void focusChanged(Host& host, InputArea* focused);
  static bool windowVisible(const Host& host);
  void syncHostVisibility(Host& host);
  void prepare(Host& host, bool layout = true);
  // A live page whose editor holds unsaved changes.
  bool unsaved(luciole::TabId page) const;
  // Asks each of `pages` that holds unsaved changes, one after the other, before `action`; with none it runs now.
  void leaveThen(std::vector<luciole::TabId> pages, std::function<void()> action);
  // Runs `command` once the pages it takes away have answered, with the selected tabs a question moved restored.
  void executeAsked(
      luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command, std::optional<luciole::Location> location
  );
  // The pages `command` on `tab` takes away: the tab, every tab of a closed pane, every tab of the pane split drops.
  std::vector<luciole::TabId>
  leavingPages(luciole::WindowId window, luciole::TabId tab, WorkspaceCommand command) const;
  // Every page of `window`, the active tab's first.
  std::vector<luciole::TabId> windowPages(luciole::WindowId window) const;
  // The hub's gate before a drive is removed: asks every page whose editor holds unsaved changes to a file of the drive
  // at `root`, then runs `action`; `abandoned` runs instead, with the reason, when it does not.
  void askBeforeDriveLeave(
      const luciole::Location& root, std::function<void()> action, OperationHub::DriveLeaveAbandoned abandoned
  );
  // Asks the editor of `page` to leave. True when it may go now, as when the page is gone; else `resume` follows the
  // question, also when that is closed without a choice and the changes are still unsaved.
  bool askPage(luciole::TabId page, std::function<void()> resume);
  // Selects `page` and makes it the active tab at once, so a question it opens is seen.
  void reveal(luciole::TabId page);
  // Asks the compositor to raise `target`, naming window `from`, which got the user's last input, as the requester.
  void activateFrom(luciole::WindowId from, luciole::WindowId target);
  // Close guard of a window: one with unsaved pages stays open, asks them and closes once they agreed. A
  // termination signal does not ask.
  bool mayClose(luciole::WindowId window);
  // Ctrl+Q: asks the unsaved pages of every window, the focused one first, then quits.
  void quit();

  // Points SVG icons of a theme that follows the color scheme at the current palette; true when that changed
  // what they draw.
  bool updateIconColorScheme();
  WaylandConnection& m_connection;
  RenderContext& m_renderer;
  TextInputService& m_input;
  luciole::WaylandTextClipboard& m_clipboard;
  luciole::BrowserSettings m_defaults;
  // Applies colors.toml before any surface is built, then follows its changes.
  luciole::PaletteWatcher m_palette;
  AnimationManager m_animations;
  luciole::ViewPreferenceWriter m_preferences;
  luciole::PinService m_pins;
  // Folder entries and file opens in browsing windows; file picker windows record nothing.
  luciole::VisitService m_visits;
  // Declared before m_pages, which read it.
  luciole::FolderViewService m_folderViews;
  // Where edited files were left; pages must go before it, as each keeps the place of its file then.
  luciole::TextPlaceService m_textPlaces;
  // Text drawn for every Workbench column preview; pages must go before it.
  luciole::TextTileService m_textTiles;
  // Folder measures every Workbench page reads; pages must go before it.
  luciole::WorkbenchServices m_workbench;
  luciole::RecentFiles m_recentFiles;
  // Unconsumed startup or last-closed window for one-shot restore; m_preserveSaved keeps disk safe until edited.
  std::optional<luciole::SavedWindow> m_restoreWindow;
  bool m_preserveSaved = false;
  bool m_suppressSession = false;
  luciole::DriveMonitor m_drives;
  bool m_drivesStarted = false;
  luciole::FileIconCache m_icons;
  // What updateIconColorScheme() last applied.
  std::vector<std::string> m_iconColorSchemeRoots;
  Palette m_iconColorSchemePalette;
  Signal<>::ScopedConnection m_paletteConnection;
  // One thumbnail pipeline for every page.
  luciole::ThumbnailService m_thumbnails;
  luciole::TabWorkspace m_model;
  // File jobs outlive the page that started them; pages must go before the hub.
  OperationHub m_hub{m_model};
  std::map<luciole::TabId, std::unique_ptr<BrowserPage>> m_pages;
  std::map<luciole::WindowId, std::unique_ptr<Host>> m_hosts;
  // Closing tabs, panes and windows, and quitting, ask pages with unsaved changes through it.
  luciole::CloseGate m_leaving;
  luciole::WindowId m_focused = 0;
  Timer m_sessionTimer;
  std::chrono::steady_clock::time_point m_sessionDeadline;
  luciole::WindowId m_dirtyWindow = 0;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
};
