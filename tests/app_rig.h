#pragma once

#include "app/library_setup.h"
#include "app/main_loop.h"
#include "app/page/active_popup.h"
#include "app/page/browser_page.h"
#include "app/workspace_application.h"
#include "clipboard/text_clipboard.h"
#include "config/settings.h"
#include "core/input/key_modifiers.h"
#include "event_loop/deferred_call_poll_source.h"
#include "event_loop/glib_poll_source.h"
#include "event_loop/timer_poll_source.h"
#include "platform/desktop_integration.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "system_data_dirs.h"
#include "temp_folder.h"
#include "test_check.h"
#include "ui/controls/button.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/text_input_client.h"
#include "ui/workbench/column_preview_view.h"
#include "wayland/popup_surface.h"
#include "wayland/text_input_service.h"
#include "wayland/wayland_connection.h"
#include "wayland_desk.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

// The application itself in a window of a compositor within the test: real pages, popups, listings, saves and the text
// engine, in a private home. A test presses keys and buttons, and looks at the scene and at the files.
namespace luciole::test {
  namespace fs = std::filesystem;

  // The home and a folder of files. A program that opens any of them leaves its mark in opened().
  struct AppFiles {
    // GLib asks for the home once, and trashes into that one for as long as the program runs. So all have the same one,
    // emptied for each.
    fs::path home = place().path() / "home";
    fs::path folder = home / "garden";
    std::optional<PrivateRuntimeDir> runtimeDir;
    bool seat = false; // whether the application has a seat, and so a clipboard

    AppFiles() {
      fs::remove_all(home);
      fs::remove_all(place().path() / "runtime");
      runtimeDir.emplace(place().path());
      fs::create_directories(folder);
      const std::pair<const char*, fs::path> places[]{
          {"HOME", home},
          {"XDG_CONFIG_HOME", home / ".config"},
          {"XDG_DATA_HOME", home / ".local/share"},
          {"XDG_CACHE_HOME", home / ".cache"},
          {"XDG_STATE_HOME", home / ".local/state"},
      };
      for (const auto& [variable, place] : places) {
        fs::create_directories(place);
        g_setenv(variable, place.c_str(), TRUE);
      }
      g_setenv("DBUS_SESSION_BUS_ADDRESS", "disabled:", TRUE);
      noSystemData();
      fs::create_directories(home / ".config/luciole");
      put(home / ".config/luciole/config.toml",
          "schema_version = 1\n[browser]\nview_mode = \"workbench\"\nshow_sidebar = false\nshow_drives = false\n"
          "show_network = false\nshow_recent = false\nremember_recent = false\nrecord_visits = false\n"
          "reduce_animations = true\nworkbench_incant_editor = true\nworkbench_instrument_collapsed = true\n"
          "workbench_jump_collapsed = true\nworkbench_ribbon_collapsed = true\nworkbench_strips = false\n"
          "workbench_preview_size = 110\n");
      fs::create_directories(home / ".local/share/applications");
      put(home / ".local/share/applications/mark.desktop",
          std::format(
              "[Desktop Entry]\nType=Application\nName=Mark\nExec=touch {}\n"
              "MimeType=text/plain;text/rust;application/octet-stream;\n",
              opened().native()
          ));
      put(home / ".config/mimeapps.list",
          "[Default Applications]\ntext/plain=mark.desktop\ntext/rust=mark.desktop\n"
          "application/octet-stream=mark.desktop\n");
    }

    static const TempFolder& place() {
      static const TempFolder folder{"luciole-app-test"};
      return folder;
    }
    fs::path opened() const { return home / "opened"; }
    fs::path trash() const { return home / ".local/share/Trash/files"; }
    static void put(const fs::path& path, std::string_view bytes) {
      TEST_CHECK((std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes).good());
    }
    // Changes a setting before the application starts.
    void set(std::string_view before, std::string_view after) const {
      const auto path = home / ".config/luciole/config.toml";
      std::ifstream input(path);
      std::string settings{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
      const auto at = settings.find(before);
      TEST_CHECK(at != std::string::npos);
      put(path, settings.replace(at, before.size(), after));
    }
    fs::path write(std::string_view name, std::string_view bytes) const {
      put(folder / name, bytes);
      return folder / name;
    }
    std::string read(std::string_view name) const {
      std::ifstream input(folder / name, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
    // The names in the folder, in order.
    std::vector<std::string> names() const {
      std::vector<std::string> out;
      for (const auto& entry : fs::directory_iterator(folder)) {
        out.push_back(entry.path().filename().string());
      }
      std::ranges::sort(out);
      return out;
    }
    std::size_t trashed() const {
      return fs::exists(trash())
          ? static_cast<std::size_t>(std::distance(fs::directory_iterator(trash()), fs::directory_iterator()))
          : 0;
    }
  };

  class AppRig {
  public:
    explicit AppRig(const AppFiles& files) : files(files), settings(load()) {
      TEST_CHECK(connection.connect());
      connection.setTextInputService(&textInput);
      desktop = &connection.extension<DesktopIntegration>();
      clipboard = std::make_unique<WaylandTextClipboard>(
          connection.display(), desktop->dataDeviceManager(), connection.seat(),
          [seat = files.seat] { return seat ? 1U : 0U; }, connection.compositor(), connection.shm()
      );
      Input::setTextClipboard(clipboard.get());
      graphics.initialize(connection.display());
      renderer.initialize(graphics);
      app = std::make_unique<WorkspaceApplication>(
          connection, renderer, textInput, *clipboard, settings, luciole::StartupMode::Normal
      );
      app->imageTextures().initialize(&graphics);
      loop = std::make_unique<MainLoop>(
          connection, std::vector<PollSource*>{&deferred, &timers, &glib, &app->imageTextures(), &tick},
          [this] { return app->running() && !m_done(); }
      );
      app->open({.locations = {Location::fromPath(files.folder.native())}, .activationToken = {}});
      until([this] { return page().root() != nullptr && list() != nullptr && !model().rows().empty(); });
      app->focus(page().boundSurface()->wlSurface(), true);
      frames();
    }
    ~AppRig() {
      app.reset();
      Input::setTextClipboard(nullptr);
      textInput.cleanup();
      connection.setTextInputService(nullptr);
    }
    AppRig(const AppRig&) = delete;
    AppRig& operator=(const AppRig&) = delete;

    BrowserPage& page() const {
      auto* const shown = app->focusedPage();
      TEST_CHECK(shown != nullptr);
      return *shown;
    }
    PageContext& context() const { return page(); }
    VirtualGridView* list() const { return context().fileList(); }
    DirectoryModel& model() const { return context().browser().model(); }

    // Runs the application until `done`, for twenty seconds at most.
    void until(const std::function<bool()>& done, std::source_location caller = std::source_location::current()) {
      if (!runs(done, std::chrono::seconds(20))) {
        std::println("the wait at line {} did not finish: {}", caller.line(), says());
        TEST_CHECK(false);
      }
    }
    // Runs it for so long, or until `done`, and tells whether it is.
    bool runs(const std::function<bool()>& done, std::chrono::milliseconds longest) {
      const auto end = std::chrono::steady_clock::now() + longest;
      m_done = [&] { return done() || std::chrono::steady_clock::now() >= end; };
      loop->run();
      m_done = [] { return true; };
      return done();
    }
    // Runs it for a while, by default for a few frames.
    void frames(std::chrono::milliseconds time = std::chrono::milliseconds(60)) {
      runs([] { return false; }, time);
    }

    void key(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) const {
      InputDispatcher::noteKeyPress(sym); // as the seat's handler
      for (const bool pressed : {true, false}) {
        app->keyboard({.sym = sym, .utf32 = pressed ? utf32 : 0, .modifiers = modifiers, .pressed = pressed});
      }
    }
    void type(std::string_view text) const {
      for (const char c : text) {
        key(static_cast<unsigned char>(c), 0, static_cast<unsigned char>(c));
      }
    }
    // What an input method makes of keys. It goes to the client of what has the focus.
    void compose(std::string text) const {
      auto& to = page().popup() ? context().popupDispatcher() : context().dispatcher();
      const auto* const area = to.focusedArea();
      if (auto* const client = area != nullptr ? area->textInputClient() : nullptr) {
        TextInputEdit edit;
        edit.commitText = std::move(text);
        edit.hasCommitText = true;
        client->textInputApplyEdit(edit);
      }
    }

    // Presses a button at a place of the window, or of the popup.
    void press(float x, float y, bool popup = false, std::uint32_t button = BTN_LEFT) {
      auto* const surface = popup ? context().popupSurface()->wlSurface() : page().boundSurface()->wlSurface();
      PointerEvent event{.type = PointerEvent::Type::Enter, .serial = ++m_serial, .surface = surface, .sx = x, .sy = y};
      app->pointer(event);
      InputDispatcher::notePointerPress();
      event.type = PointerEvent::Type::Button;
      event.button = button;
      for (const bool pressed : {true, false}) {
        event.serial = ++m_serial;
        event.pressed = pressed;
        event.time = m_time += 1000;
        app->pointer(event);
        if (popup && context().popupSurface() == nullptr) {
          return;
        }
      }
    }
    // Moves the pointer with the button down, and does something else before it is let go.
    void drag(
        float x, float y, float toX, float toY, std::uint32_t button = BTN_LEFT, const std::function<void()>& held = {}
    ) {
      auto* const surface = page().boundSurface()->wlSurface();
      PointerEvent event{.type = PointerEvent::Type::Enter, .serial = ++m_serial, .surface = surface, .sx = x, .sy = y};
      app->pointer(event);
      InputDispatcher::notePointerPress();
      event.button = button;
      for (const bool pressed : {true, false}) {
        event.type = PointerEvent::Type::Button;
        event.serial = ++m_serial;
        event.pressed = pressed;
        event.time = m_time += 1000;
        app->pointer(event);
        if (pressed) {
          event.type = PointerEvent::Type::Motion;
          event.sx = toX;
          event.sy = toY;
          app->pointer(event);
          if (held) {
            held();
          }
        }
      }
    }
    void click(const Node& node, bool popup = false) {
      const auto at = sceneRect(node);
      press(at.x + at.width / 2, at.y + at.height / 2, popup);
    }

    template <typename T> static T* find(Node* under, const std::function<bool(const T&)>& fits = {}) {
      if (under == nullptr || !under->visible()) {
        return nullptr;
      }
      if (auto* const found = dynamic_cast<T*>(under); found != nullptr && (!fits || fits(*found))) {
        return found;
      }
      for (const auto& child : under->children()) {
        if (auto* const found = find<T>(child.get(), fits)) {
          return found;
        }
      }
      return nullptr;
    }
    static Button* button(Node* under, std::string_view label) {
      return find<Button>(under, [&](const Button& each) {
        return each.label() != nullptr && each.label()->text() == label;
      });
    }
    // The button of the popup with this label.
    void answer(std::string_view label) {
      frames(); // which put the buttons where they are
      auto* const found = button(context().activePopup().scene(), label);
      TEST_CHECK(found != nullptr);
      click(*found, true);
    }
    bool asks() const { return context().activePopup().kind() == ActivePopup::Kind::SaveChanges; }

    // The first column preview, which shows the file under the list's cursor, and its editor.
    ColumnPreviewView* slot() const { return find<ColumnPreviewView>(page().root()); }
    ColumnPreviewEditBar bar() const { return slot() != nullptr ? slot()->editBar() : ColumnPreviewEditBar{}; }
    EngineEditorView* editor() const {
      return slot() != nullptr ? dynamic_cast<EngineEditorView*>(slot()->content()) : nullptr;
    }
    std::string shownName() const { return slot() != nullptr ? slot()->nameLabel().text() : std::string(); }
    bool edits(std::string_view name) const {
      return editor() != nullptr && editor()->settled() && shownName() == name && page().editorFocused();
    }
    std::string says() const {
      const auto shown = bar();
      const auto cursor = model().selection().focused;
      const auto* const entry = cursor ? model().entry(*cursor) : nullptr;
      return std::format(
          "'{}' editing {} enable {} reason '{}' notice '{}', cursor '{}', popup {}, editor focused {}", shownName(),
          shown.editing, shown.enableAvailable, shown.reason, shown.notice, entry != nullptr ? entry->name : "none",
          static_cast<int>(context().activePopup().kind()), page().editorFocused()
      );
    }

    // Presses the row of the list, later than a second press would make a double click.
    void choose(std::string_view name, std::source_location caller = std::source_location::current()) {
      const auto at = [&] -> std::optional<LayoutRect> {
        const auto& rows = model().rows();
        for (std::size_t i = 0; i < rows.size(); ++i) {
          if (model().entry(rows[i])->name == name) {
            return list()->itemRect(i);
          }
        }
        return std::nullopt;
      };
      until([&] { return at().has_value(); }, caller);
      until([&] { return std::chrono::steady_clock::now() >= m_nextPress; }, caller);
      press(at()->x + 60, at()->y + at()->height / 2);
      m_nextPress = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
    }
    // Presses it, waits for its text, and presses Enable Editing.
    void edit(std::string_view name, std::source_location caller = std::source_location::current()) {
      choose(name, caller);
      until([&] { return shownName() == name && bar().enableAvailable; }, caller);
      frames();
      click(slot()->enableEditingButton());
      until([&] { return edits(name); }, caller);
    }

    const AppFiles& files;

  private:
    static BrowserSettings load() {
      ConfigService config(ConfigPaths::fromEnvironment());
      TEST_CHECK(config.reload());
      setActiveKeybinds(config.settings().browser.keybinds);
      installKeybindMatchers();
      return config.settings().browser;
    }
    // Has the loop look every few milliseconds whether it is done.
    struct Tick final : PollSource {
      int pollTimeoutMs() const override { return 2; }
      void dispatch(const std::vector<pollfd>& /*fds*/, std::size_t /*start*/) override {}
      void doAddPollFds(std::vector<pollfd>& /*fds*/) override {}
    };

  public:
    WaylandDesk desk{files.seat};
    BrowserSettings settings;
    GlibPollSource glib;
    DeferredCallPollSource deferred;
    TimerPollSource timers;
    Tick tick;
    TextInputService textInput;
    WaylandConnection connection;
    DesktopIntegration* desktop = nullptr;
    std::unique_ptr<WaylandTextClipboard> clipboard;
    GlSharedContext graphics;
    RenderContext renderer;
    std::unique_ptr<WorkspaceApplication> app;
    std::unique_ptr<MainLoop> loop;

  private:
    std::function<bool()> m_done = [] { return true; };
    std::chrono::steady_clock::time_point m_nextPress;
    std::uint32_t m_serial = 0;
    std::uint32_t m_time = 0;
  };
} // namespace luciole::test
