#pragma once

#include "app/page/key_owner.h"
#include "app/page/preview_edit_controller.h"
#include "app/page/workbench_preview.h"
#include "browser/miller_columns.h"
#include "browser/workbench_services.h"
#include "code_editor_rig.h"
#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "imaging/text_tile_service.h"
#include "media/media_player.h"
#include "png_writer.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "scene_capture.h"
#include "system_data_dirs.h"
#include "temp_folder.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/file_icon_cache.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/controls/button.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/label.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/column_preview_view.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <limits>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// A mounted Workbench session whose column preview edits real text files in a private folder, through the real
// loaders, the editor and the save layer, laid out and drawn offscreen frame by frame as a page does. The question
// stands in for the page's dialog: it records what was asked and is answered through its own callbacks.
namespace luciole::test::edit {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using Question = PreviewEditController::Question;

  inline constexpr int kWidth = 1100;
  inline constexpr int kHeight = 700;

  // A private folder with a home of its own, so nothing under the user's home is read or written.
  struct Files {
    TempFolder temp{"luciole-preview-edit-test"};
    fs::path home = temp.path() / "home";
    fs::path folder = temp.path() / "files";
    luciole::test::PrivateRuntimeDir runtimeDir{temp.path()};

    Files() {
      fs::create_directories(home);
      fs::create_directories(folder);
      for (const char* variable : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"}) {
        g_setenv(variable, home.c_str(), TRUE);
      }
      noSystemData();
    }

    fs::path write(const std::string& name, std::string_view bytes, mode_t mode = 0644) const {
      const auto path = folder / name;
      fs::create_directories(path.parent_path());
      TEST_CHECK((std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes).good());
      TEST_CHECK(::chmod(path.c_str(), mode) == 0);
      return path;
    }

    std::string read(const std::string& name) const {
      std::ifstream input(folder / name, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
  };

  // The middle of the Workbench gives names to Pango as they are, which warns of one that is not UTF-8. While this
  // lives, a warning does not end the test.
  struct NamesOfAnyBytes {
    GLogLevelFlags before = g_log_set_always_fatal(G_LOG_LEVEL_ERROR);
    NamesOfAnyBytes() = default;
    ~NamesOfAnyBytes() { g_log_set_always_fatal(before); }
    NamesOfAnyBytes(const NamesOfAnyBytes&) = delete;
    NamesOfAnyBytes& operator=(const NamesOfAnyBytes&) = delete;
  };

  // What tells two revisions of a file apart.
  struct Revision {
    ino_t inode = 0;
    timespec modified{};
    timespec changed{};
    off_t size = 0;
    bool operator==(const Revision& other) const {
      return inode == other.inode
          && size == other.size
          && modified.tv_sec == other.modified.tv_sec
          && modified.tv_nsec == other.modified.tv_nsec
          && changed.tv_sec == other.changed.tv_sec
          && changed.tv_nsec == other.changed.tv_nsec;
    }
  };

  inline Revision revisionOf(const fs::path& path) {
    struct stat info{};
    TEST_CHECK(::stat(path.c_str(), &info) == 0);
    return {.inode = info.st_ino, .modified = info.st_mtim, .changed = info.st_ctim, .size = info.st_size};
  }

  inline void keepForViewing(const ::test::GlPixels& pixels, const std::string& name) {
    const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR");
    if (dir == nullptr || dir[0] == '\0') {
      return;
    }
    const auto path = fs::path(dir) / name;
    TEST_CHECK(::test::writePng(pixels, path));
    std::println("wrote {}", path.string());
  }

  // The first node of this kind in a node.
  template <typename View> View* viewIn(Node* node) {
    if (auto* const found = dynamic_cast<View*>(node); found != nullptr || node == nullptr) {
      return found;
    }
    for (const auto& child : node->children()) {
      if (auto* const found = viewIn<View>(child.get())) {
        return found;
      }
    }
    return nullptr;
  }

  struct Rig {
    const Files& files;
    ::test::SceneCapture& capture;
    WorkbenchServices services{std::numeric_limits<std::size_t>::max()};
    TextTileService text;
    ThumbnailService thumbnails;
    FileIconCache icons;
    AnimationManager animations;
    BrowserController browser{{}, false};
    MillerColumns* miller = nullptr; // set once the Columns view replaces the list, as the page's is
    editor::MemoryClipboard clipboard;
    InputDispatcher dispatcher;
    Node parent;
    Node* pane = nullptr;
    InputArea* listFocus = nullptr;
    std::optional<Question> question;                        // the question shown now
    std::vector<std::vector<EditorCommand>> menu;            // the commands of the menu asked for last
    std::optional<PreviewEditController::Uses> uses;         // a search asked for
    std::optional<PreviewEditController::Renaming> renaming; // another name asked for
    bool popup = false;                                      // a menu or dialog of the editor has the keyboard
    std::string popupKeys;                                   // what that got
    std::string listKeys;                                    // what the file list got
    KeyOwner keys;                                           // as the page's
    std::vector<Location> opens;                             // files the editor asked the list to show
    std::vector<std::optional<Location>> openedIn;           // and in which list; none for their folders
    int editorShows = 0;                                     // times the editor asked for its view
    std::vector<Location> scripts;                           // files the user's scripts were asked for
    std::vector<std::string> links;                          // addresses of links clicked
    std::vector<std::pair<bool, bool>> wraps;                // kinds of text to wrap or not
    int asks = 0;
    int dismissals = 0;
    int frameRequests = 0;
    int redraws = 0;   // frames for the pointer alone
    int refreshes = 0; // listings the page would list anew after a save: Recent's, which does not watch its files
    int reveals = 0;   // cursors the editor had to put back; none while the model keeps the cursor on a replaced file
    int width = kWidth;
    int height = kHeight;
    WorkbenchChoices choices;      // what the view is told each frame
    std::vector<std::string> told; // failed saves' sentences shown in an open question
    bool mayAsk = true;
    std::unique_ptr<PreviewEditController> editor; // outlives the preview, as the page's does
    std::unique_ptr<WorkbenchSession> session;
    std::unique_ptr<WorkbenchPreview> preview;
    Clock::duration skew{};
    std::uint32_t serial = 0;
    ::test::GlPixels pixels;

    Rig(const Files& fixture, ::test::SceneCapture& rig, const fs::path& folder) : files(fixture), capture(rig) {
      parent.setAnimationManager(&animations);
      auto made = std::make_unique<Node>();
      made->setFlexGrow(1);
      listFocus = static_cast<InputArea*>(made->addChild(std::make_unique<InputArea>()));
      pane = parent.addChild(std::move(made));
      browser.open(Location::fromPath(folder.native()));
      until([this] { return browser.model().snapshot().status == DirectoryStatus::Ready; });
      editor = std::make_unique<PreviewEditController>(PreviewEditController::Hooks{
          .frameNeeded = [this] { ++frameRequests; },
          .modifiers = [] { return 0U; },
          .clipboard = &clipboard,
          .focused = [this](const InputArea& area) { return dispatcher.focusedArea() == &area; },
          .focus = [this](InputArea& area) { dispatcher.setFocus(&area); },
          .focusList =
              [this](bool asked) {
                keys.update(editor->textFocused(), {}, true, KeyOwner::Clock::now());
                if (asked) {
                  keys.goToPage();
                }
                dispatcher.setFocus(listFocus);
              },
          .reveal =
              [this](const Location& file) {
                if (restoreCursor(listModel(), file)) {
                  ++reveals;
                }
              },
          .select = [this](const Location& file) { return selectFile(listModel(), file); },
          .saved =
              [this](const Location& file) {
                if (listsRecentFile(listModel(), file)) {
                  ++refreshes;
                }
              },
          .mayAsk = [this] { return mayAsk; },
          .ask =
              [this](Question asked) {
                ++asks;
                question = std::move(asked);
                return true;
              },
          .tell =
              [this](const std::string& sentence, bool saves) {
                told.push_back(sentence);
                if (question) {
                  question->sentence = sentence;
                  question->saves = saves;
                }
              },
          .dismiss =
              [this] {
                ++dismissals;
                // The popup closes as the page's does: its close is reported after the dismissal.
                if (auto shown = std::exchange(question, std::nullopt)) {
                  shown->closed();
                }
              },
          .menu = [this](auto groups, LayoutRect) { menu = std::move(groups); },
          .uses = [this](auto asked) { uses = std::move(asked); },
          .open =
              [this](const Location& file, const std::optional<Location>& list) {
                opens.push_back(file);
                openedIn.push_back(list);
              },
          .showEditor = [this] { ++editorShows; },
          .listsRecent = [this](const Location& file) { return listsRecentFile(listModel(), file); },
          .redrawNeeded = [this] { ++redraws; },
          .scripts = [this](const Location& file, std::size_t, int) { scripts.push_back(file); },
          .link = [this](const Location& address) { links.push_back(address.uri()); },
          .lateKey =
              [this](const InputArea::KeyData& key) { return (popup || editor->textFocused()) && (route(key), true); },
          .lateText = [this](const TextInputEdit& edit) { return lateText(edit); },
          .awaited = [this] { keys.goToEditor(); },
          .rename = [this](auto asked) { renaming = std::move(asked); },
          .wrapChosen = [this](bool prose, bool on) { wraps.emplace_back(prose, on); },
      });
      mount();
    }
    ~Rig() { unmount(); }

    // The model of the list the page shows: the Columns view's focused column, else the one list.
    DirectoryModel& listModel() {
      return miller != nullptr && miller->enabled() ? miller->active().model() : browser.model();
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    // The Workbench view and its column preview, as the page's mode makes them.
    void mount() {
      session = std::make_unique<WorkbenchSession>(
          *pane, listFocus, services.measureCache(), icons, [] { return 0U; },
          WorkbenchModelOptions{.ancestorLevels = 0}
      );
      preview = std::make_unique<WorkbenchPreview>(
          session->previewSlot(), WorkbenchPreviewWorkers{.text = &text, .thumbnails = &thumbnails},
          MediaPlayer::available(),
          WorkbenchPreview::Hooks{
              .frameNeeded = {},
              .open = {},
              .overlay = {},
              .previewSizeChosen = {},
              .clock = [this] { return Clock::now() + skew; },
          }
      );
      preview->setEditor(*editor);
      dispatcher.setSceneRoot(&session->view());
    }

    // Another view mode: the preview goes before the session, as the page's does.
    void unmount() {
      dispatcher.setSceneRoot(nullptr);
      preview.reset();
      session.reset();
    }

    // At most 4000 rounds of the main context and the timers.
    void until(const std::function<bool()>& done) {
      for (std::size_t round = 0; round < 4000 && !done(); ++round) {
        pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(done());
    }

    static void pump() {
      for (int i = 0; i < 64 && g_main_context_iteration(nullptr, FALSE) != FALSE; ++i) {
      }
      TimerManager::instance().tick();
      for (auto& call : DeferredCall::takePending()) {
        call();
      }
    }

    // One page frame: work that arrived, the session, the preview and the editor before layout, then layout and
    // drawing, then the slot's placement after layout.
    void frame() {
      pump();
      editor->onFrame();
      editor->watch(browser.model()); // as the page does
      if (!session) {
        return;
      }
      animations.tick(16);
      session->update(workbenchFeed(browser), choices);
      preview->update();
      pixels = capture.capture(session->view(), width, height, 1);
      auto& slot = session->previewSlot();
      std::optional<LayoutRect> bounds;
      if (session->shows(slot) && slot.width() > 0 && slot.height() > 0) {
        LayoutRect at{.x = 0, .y = 0, .width = slot.width(), .height = slot.height()};
        Node::absolutePosition(&slot, at.x, at.y);
        bounds = session->previewInJump() ? jumpPreviewBounds(at) : previewBounds(at);
      }
      preview->place(*session, browser.model(), bounds, 1);
      thumbnails.endFrame();
    }

    // Half a second of frames, so the controls' fades end.
    void idle() {
      for (int i = 0; i < 30; ++i) {
        frame();
      }
    }

    // At most 1000 frames until `done`. A slow machine takes longer for each but needs hardly more of them: the longest
    // waits take between fifty and two hundred.
    void frames(const std::function<bool()>& done, std::source_location caller = std::source_location::current()) {
      for (int i = 0; i < 1000 && !done(); ++i) {
        frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (!done()) {
        std::println("the wait at line {} did not finish", caller.line());
        report();
      }
      TEST_CHECK(done());
    }

    // What the slot shows, for a wait that failed.
    void report() const {
      if (!session) {
        std::println("no view; editing {}, asks {}", editor->gate().editing(), asks);
        return;
      }
      const auto& shown = bar();
      std::println(
          "slot '{}': tiles {}, editor {}, message '{}'; bar shown {} editing {} enable {} reason '{}' notice '{}'; "
          "editing {} unsaved {} saving {} asking {}; asks {}",
          slot().nameLabel().text(), tiles() != nullptr, codeEditor() != nullptr, slot().message(), shown.shown,
          shown.editing, shown.enableAvailable, shown.reason, shown.notice, editor->gate().editing(), editor->unsaved(),
          editor->saving(), editor->gate().asking(), asks
      );
      std::println(
          "columns aim at a file {}, placed {}, slot shown {} {}x{}, kind {}, load {}",
          session->lookahead().preview().has_value(), session->columnPreview().placement().has_value(),
          session->shows(slot()), slot().width(), slot().height(), preview->kind().has_value(),
          preview->load() != nullptr
      );
      std::println(
          "cursor {}, target {}, rows {}, generation {}, folder {}, status {}",
          workbenchFeed(browser).cursor.has_value(), session->state().target().has_value(),
          browser.model().rows().size(), browser.model().snapshot().generation,
          browser.model().snapshot().location ? browser.model().snapshot().location->uri() : std::string("none"),
          static_cast<int>(browser.model().snapshot().status)
      );
    }

    // The list's row of `name`, with these many bytes when `size` tells them; none until the list has heard of it.
    std::optional<EntryId> row(std::string_view name, std::optional<std::uint64_t> size = std::nullopt) const {
      const auto& model = browser.model();
      for (const auto id : model.rows()) {
        const auto* const entry = model.entry(id);
        if (entry->name == name && (!size || entry->size == size)) {
          return id;
        }
      }
      return std::nullopt;
    }

    void select(std::string_view name) {
      frames([&] { return row(name).has_value(); });
      TEST_CHECK(browser.model().select(*row(name)));
    }

    ColumnPreviewView& slot() const { return session->previewSlot(); }
    const ColumnPreviewEditBar& bar() const { return slot().editBar(); }
    CodeEditorView* codeEditor() const { return dynamic_cast<CodeEditorView*>(slot().content()); }
    TextTileView* tiles() const { return dynamic_cast<TextTileView*>(slot().content()); }

    // The file is shown read-only, as text, and its edit bar says whether it can be edited.
    bool offered() const {
      const auto* shown = tiles();
      return shown != nullptr
          && shown->settled()
          && bar().shown
          && !bar().editing
          && (bar().enableAvailable || !bar().reason.empty());
    }

    // Selects `name`, lets the dwell pass and frames until its text and its edit bar show.
    void visit(std::string_view name) {
      select(name);
      frame();
      skew += WorkbenchPreview::kDwell;
      frames([this] { return offered(); });
      TEST_CHECK(slot().nameLabel().text() == name);
    }

    // A click with no frame after it, for what is to be seen before a save that it starts can end.
    void press(const Node& node) {
      float x = 0;
      float y = 0;
      Node::absolutePosition(&node, x, y);
      x += node.width() / 2;
      y += node.height() / 2;
      dispatcher.pointerEnter(x, y, ++serial);
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, 0, false);
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, 0, false);
    }

    void click(const Node& node) {
      press(node);
      frame();
    }

    // Visits `name`, presses Enable Editing and frames until the editor has the keyboard.
    void edit(std::string_view name) {
      visit(name);
      TEST_CHECK(bar().enableAvailable);
      click(slot().enableEditingButton());
      frames([this] { return codeEditor() != nullptr && editor->textFocused() && codeEditor()->settled(); });
      TEST_CHECK(bar().editing && !bar().unsaved && !bar().saveAvailable);
    }

    // As BrowserPage::lateText().
    bool lateText(const TextInputEdit& edit) const {
      const auto* const area = editor->textFocused() ? dispatcher.focusedArea() : nullptr;
      auto* const client = area != nullptr ? area->textInputClient() : nullptr;
      return client != nullptr && (client->textInputApplyEdit(edit), true);
    }

    // As BrowserPage::routeKey(): to a popup, or to the editor while it has the keyboard, or to the list while the
    // page has the keys.
    bool route(const InputArea::KeyData& key) {
      if (popup) {
        popupKeys += static_cast<char>(key.sym);
        return true;
      }
      if (editor->textFocused()) {
        keys.update(true, {}, true, KeyOwner::Clock::now());
        return editor->key(key);
      }
      keys.update(false, {}, true, KeyOwner::Clock::now());
      if (keys.page()) {
        editor->heard();
        listKeys += static_cast<char>(key.sym);
      }
      return false;
    }
    // A key offered as the page offers it: kept while the editor has it wait.
    bool key(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
      const InputArea::KeyData key{
          .sym = sym, .utf32 = utf32, .modifiers = modifiers, .pressed = true, .preedit = false
      };
      const bool taken = editor->keeps(key, popup || question.has_value()) || route(key);
      frame();
      return taken;
    }

    void type(std::string_view text) {
      for (const char c : text) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        TEST_CHECK(key(code, 0, code));
      }
    }

    // Ctrl+S, then frames until the save ends.
    void saveKeys() {
      TEST_CHECK(key('s', KeyMod::Ctrl));
      frames([this] { return !editor->saving(); });
    }

    // The question's Save, then frames until the save ends.
    void answerSave() {
      TEST_CHECK(question.has_value());
      if (question) {
        question->save();
      }
      frames([this] { return !editor->saving(); });
      frame();
    }

    // No pressed, as against the close button or Escape, which choose nothing.
    void chooseNo() {
      TEST_CHECK(question.has_value());
      if (auto shown = std::exchange(question, std::nullopt)) {
        shown->no();
        shown->closed();
      }
      frame();
    }

    // The question closed without a choice: Escape or the close button.
    void dismiss() {
      TEST_CHECK(question.has_value());
      if (auto shown = std::exchange(question, std::nullopt)) {
        shown->closed();
      }
      frame();
    }
  };
} // namespace luciole::test::edit
