#include "config/text_places.h"
#include "cursor-shape-v1-client-protocol.h"
#include "garden_rig.h"
#include "ui/controls/code_editor_view.h"
#include "ui/controls/tooltip_presenter.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <print>
#include <span>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

// How many frames a key draws while a file's text is edited, and that all it changes is drawn without another event.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  // A file longer than the editor is high.
  std::string rows() {
    std::string text = "fn water() {}\n";
    for (int i = 0; i < 200; ++i) {
      text += std::format("fn row{}() {{ water(); }}\n", i);
    }
    return text;
  }

  struct Edited : Garden {
    explicit Edited(bool engine) {
      write("long.rs", rows());
      before = names();
      if (!engine) {
        set("workbench_incant_editor = true", "workbench_incant_editor = false");
      }
    }
  };

  // Whether the editor, if there still is one, has nothing more to show.
  bool calm(const Rig& rig) {
    if (auto* const view = rig.editor()) {
      return view->settled();
    }
    const auto* const builtIn = rig.slot() != nullptr ? dynamic_cast<CodeEditorView*>(rig.slot()->content()) : nullptr;
    return builtIn == nullptr || builtIn->settled();
  }

  // Until the editor has nothing more to show and no picture has come for a while.
  void atRest(Rig& rig) {
    int seen = -1;
    auto since = std::chrono::steady_clock::now();
    rig.until([&] {
      const auto now = std::chrono::steady_clock::now();
      if (!calm(rig) || WaylandDesk::drawn() != seen) {
        seen = WaylandDesk::drawn();
        since = now;
      }
      return now - since >= 150ms;
    });
  }

  void edit(Rig& rig) {
    rig.choose("long.rs");
    rig.until([&] { return rig.shownName() == "long.rs" && rig.bar().enableAvailable; });
    rig.frames();
    rig.click(rig.slot()->enableEditingButton());
    rig.until([&] { return rig.page().editorFocused() && calm(rig); });
    rig.type("x");
    rig.until([&] { return rig.bar().unsaved; });
    atRest(rig);
  }

  void describe(const Node& node, std::string& out, int depth) {
    // Carets blink by themselves.
    const bool caret = node.width() >= 1.0F && node.width() <= 1.25F && node.height() > 1.0F;
    if (!node.visible() || caret || depth > 64) {
      return;
    }
    out += std::format(
        "{}{} {} {} {} {}", std::string(static_cast<std::size_t>(depth), ' '), typeid(node).name(), node.x(), node.y(),
        node.width(), node.height()
    );
    if (const auto* const label = dynamic_cast<const Label*>(&node)) {
      out += " " + label->text();
    }
    if (const auto* const view = dynamic_cast<const EngineEditorView*>(&node)) {
      const auto caret = view->caretRect().value_or(LayoutRect{});
      out += std::format(" quads {} caret {} {}", view->quads(), caret.x, caret.y);
    }
    if (const auto* const view = dynamic_cast<const CodeEditorView*>(&node)) {
      const auto caret = view->caretRect();
      out += std::format(" caret {} {}", caret.x, caret.y);
    }
    out += '\n';
    for (const auto& child : node.children()) {
      describe(*child, out, depth + 1);
    }
  }

  const Node* window(const Rig& rig) {
    const Node* node = rig.page().root();
    while (node != nullptr && node->parent() != nullptr) {
      node = node->parent();
    }
    return node;
  }

  std::string picture(const Rig& rig) {
    std::string out;
    if (const auto* const root = window(rig)) {
      describe(*root, out, 0);
    }
    if (rig.page().popup()) {
      if (const auto* const scene = rig.context().activePopup().scene()) {
        describe(*scene, out, 0);
      }
    }
    return out;
  }

  // What the window's surface has done since the last call. A picture that did not change sends no buffer, so the
  // compositor's count does not tell this.
  SurfaceIdleProfileEntry windowDid(const Rig& rig) {
    const Surface& window = *rig.page().boundSurface();
    const auto address = std::format("@{:x} ", reinterpret_cast<std::uintptr_t>(&window)); // as in the entry's label
    for (auto& entry : Surface::takeIdleProfileSnapshot(true).surfaces) {
      if (entry.label.contains(address)) {
        return entry;
      }
    }
    return {};
  }

  // What is shown after a key stays as it is when the window is updated anew.
  void isDrawn(Rig& rig, std::string_view key) {
    atRest(rig);
    const auto shown = picture(rig);
    windowDid(rig);
    rig.page().boundSurface()->requestUpdate();
    bool passed = false; // any pass after that call carries the update, a blinking caret's too
    rig.until([&] {
      passed = passed || windowDid(rig).prepareCallbacks > 0;
      return passed && calm(rig);
    });
    const auto updated = picture(rig);
    if (shown != updated) {
      std::size_t at = 0;
      while (at < shown.size() && at < updated.size() && shown[at] == updated[at]) {
        ++at;
      }
      const auto from = at < 200 ? 0 : at - 200;
      std::println(
          "after {} the window was behind:\n{}\n--- updated:\n{}", key, shown.substr(from, 400),
          updated.substr(from, 400)
      );
      TEST_CHECK(false);
    }
  }

  struct Chord {
    std::string_view name;
    std::uint32_t sym;
    std::uint32_t modifiers = 0;
    std::uint32_t utf32 = 0;
  };

  const Chord kChords[] = {
      {"a letter", 'a', 0, 'a'},
      {"Return", XKB_KEY_Return},
      {"Backspace", XKB_KEY_BackSpace},
      {"Delete", XKB_KEY_Delete},
      {"Left", XKB_KEY_Left},
      {"Right", XKB_KEY_Right},
      {"Down", XKB_KEY_Down},
      {"Up at the top", XKB_KEY_Up},
      {"End", XKB_KEY_End},
      {"Ctrl+End", XKB_KEY_End, kCtrl},
      {"Shift+Down", XKB_KEY_Down, KeyMod::Shift},
      {"Page Down", XKB_KEY_Page_Down},
      {"Page Up", XKB_KEY_Page_Up},
      {"Tab", XKB_KEY_Tab},
      {"Shift+Tab", XKB_KEY_ISO_Left_Tab, KeyMod::Shift},
      {"Ctrl+A", 'a', kCtrl},
      {"Ctrl+C", 'c', kCtrl},
      {"Ctrl+X", 'x', kCtrl},
      {"Ctrl+V", 'v', kCtrl},
      {"Ctrl+Z", 'z', kCtrl},
      {"Ctrl+Y", 'y', kCtrl},
      {"Ctrl+D", 'd', kCtrl},
      {"Ctrl+slash", XKB_KEY_slash, kCtrl},
      {"Ctrl+S", 's', kCtrl},
      {"Escape", XKB_KEY_Escape},
      {"F2", XKB_KEY_F2},
      {"F12", XKB_KEY_F12},
      {"Shift+F12", XKB_KEY_F12, KeyMod::Shift},
      {"Ctrl+Shift+O", 'O', kCtrl | KeyMod::Shift},
      {"Ctrl+G", 'g', kCtrl},
      {"Ctrl+Space", XKB_KEY_space, kCtrl},
      {"Shift+F10", XKB_KEY_F10, KeyMod::Shift},
      {"Ctrl+F", 'f', kCtrl},
      {"Ctrl+H", 'h', kCtrl},
      {"Ctrl+K", 'k', kCtrl},
      {"Ctrl+L", 'l', kCtrl},
      {"Ctrl+T", 't', kCtrl},
      {"Ctrl+W", 'w', kCtrl},
      {"Ctrl+Shift+T", 'T', kCtrl | KeyMod::Shift},
      {"Ctrl+Tab", XKB_KEY_Tab, kCtrl},
      {"Ctrl+Page Down", XKB_KEY_Page_Down, kCtrl},
      {"Ctrl+1", '1', kCtrl},
      {"Ctrl+3", '3', kCtrl},
      {"Ctrl+N", 'n', kCtrl},
      {"Ctrl+Q", 'q', kCtrl},
      {"Ctrl+Shift+W", 'W', kCtrl | KeyMod::Shift},
      {"Ctrl+comma", ',', kCtrl},
      {"Ctrl+plus", '+', kCtrl},
      {"F1", XKB_KEY_F1},
      {"F3", XKB_KEY_F3},
      {"F5", XKB_KEY_F5},
      {"F6", XKB_KEY_F6},
      {"F9", XKB_KEY_F9},
      {"F11", XKB_KEY_F11},
      {"Alt+Up", XKB_KEY_Up, kAlt},
      {"Alt+Left", XKB_KEY_Left, kAlt},
      {"Alt+Down", XKB_KEY_Down, kAlt},
  };

  // Each key in an application of its own. The keys are in three parts, to keep a run short.
  void everyKeyIsDrawn(bool engine, std::size_t part) {
    const auto size = std::size(kChords);
    for (const auto& chord : std::span(kChords).subspan(part * size / 3, ((part + 1) * size / 3) - (part * size / 3))) {
      std::println("  {}", chord.name);
      const Edited files(engine);
      Rig rig(files);
      edit(rig);
      rig.key(chord.sym, chord.modifiers, chord.utf32);
      isDrawn(rig, chord.name);
    }
  }

  // Keys that go to what a key opened, an input method's text, and a key that repeats.
  void whatFollowsIsDrawn(bool engine) {
    const Edited files(engine);
    Rig rig(files);
    edit(rig);
    rig.compose("y");
    isDrawn(rig, "an input method's text");
    rig.app->keyboard({.sym = '\'', .utf32 = '\'', .pressed = true, .preedit = true});
    isDrawn(rig, "a dead key");
    rig.key(XKB_KEY_Escape);
    isDrawn(rig, "Escape of a dead key");
    rig.app->keyboard({.sym = 'r', .utf32 = 'r', .pressed = true});
    for (int i = 0; i < 3; ++i) {
      rig.app->keyboard({.sym = 'r', .utf32 = 'r', .pressed = true, .repeat = true});
    }
    isDrawn(rig, "a key that repeats");
    for (const auto& opener :
         {Chord{"Ctrl+F", 'f', kCtrl}, Chord{"Ctrl+G", 'g', kCtrl}, Chord{"Ctrl+Shift+O", 'O', kCtrl | KeyMod::Shift},
          Chord{"Ctrl+Space", XKB_KEY_space, kCtrl}, Chord{"Shift+F10", XKB_KEY_F10, KeyMod::Shift},
          Chord{"F2", XKB_KEY_F2}}) {
      rig.key(opener.sym, opener.modifiers);
      isDrawn(rig, opener.name);
      rig.type("w");
      isDrawn(rig, "a letter in what was opened");
      rig.key(XKB_KEY_Down);
      isDrawn(rig, "Down in what was opened");
      rig.key(XKB_KEY_Escape);
      isDrawn(rig, "Escape of what was opened");
    }
    // Escape ends what is still open in the text first.
    for (int i = 0; i < 4 && !rig.asks(); ++i) {
      rig.key(XKB_KEY_Escape);
      isDrawn(rig, "Escape that leaves the text");
    }
    TEST_CHECK(rig.asks());
    rig.answer("No");
    isDrawn(rig, "No");
  }

  void engineKeys1(const LateEngine& /*engine*/) { everyKeyIsDrawn(true, 0); }
  void engineKeys2(const LateEngine& /*engine*/) { everyKeyIsDrawn(true, 1); }
  void engineKeys3(const LateEngine& /*engine*/) { everyKeyIsDrawn(true, 2); }
  void engineFollowing(const LateEngine& /*engine*/) { whatFollowsIsDrawn(true); }
  void builtInKeys1(const LateEngine& /*engine*/) { everyKeyIsDrawn(false, 0); }
  void builtInKeys2(const LateEngine& /*engine*/) { everyKeyIsDrawn(false, 1); }
  void builtInKeys3(const LateEngine& /*engine*/) { everyKeyIsDrawn(false, 2); }
  void builtInFollowing(const LateEngine& /*engine*/) { whatFollowsIsDrawn(false); }

  void oneFramePerCharacter(const LateEngine& engine) {
    for (const bool incant : {true, false}) {
      const Edited files(incant);
      Rig rig(files);
      edit(rig);
      for (const char c : std::string_view("abc")) {
        engine.delay(incant ? 150 : 0, incant ? 150 : 0, 1);
        windowDid(rig);
        rig.key(static_cast<unsigned char>(c), 0, static_cast<unsigned char>(c));
        rig.frames(500ms);
        const auto renders = windowDid(rig).renders; // those that left the picture as it was too
        if (renders != 1) {
          std::println("{} editor: {} frames for one character", incant ? "Incant" : "built-in", renders);
          TEST_CHECK(false);
        }
        engine.delay(0, 0, 1);
      }
    }
  }

  // A menu and a question leave the focus on the editor, and the window still follows the keys they take.
  void aKeyWithAPopupUpdatesTheWindow(const LateEngine& /*engine*/) {
    for (const bool incant : {true, false}) {
      std::vector<std::pair<Chord, Chord>> ways{{{"Ctrl+W", 'w', kCtrl}, {"Tab", XKB_KEY_Tab}}};
      if (incant) { // the built-in editor has no menu
        ways.push_back({{"Shift+F10", XKB_KEY_F10, KeyMod::Shift}, {"Down", XKB_KEY_Down}});
      }
      for (const auto& [opener, inside] : ways) {
        const Edited files(incant);
        Rig rig(files);
        edit(rig);
        rig.key(opener.sym, opener.modifiers);
        rig.until([&] { return rig.page().popup(); });
        atRest(rig);
        TEST_CHECK(rig.page().editorFocused());
        windowDid(rig);
        rig.key(inside.sym, inside.modifiers);
        const bool asked = windowDid(rig).requestUpdate > 0; // by the key itself, which a blinking caret never does
        rig.frames(100ms);
        if (!asked || windowDid(rig).prepareCallbacks == 0) {
          std::println(
              "{} editor: no update for {} after {}", incant ? "Incant" : "built-in", inside.name, opener.name
          );
          TEST_CHECK(false);
        }
      }
    }
  }

  void aKeyHidesTheTooltip(const LateEngine& engine) {
    const Edited files(true);
    Rig rig(files);
    edit(rig);
    const auto* const root = window(rig);
    auto* const tipped = AppRig::find<InputArea>(const_cast<Node*>(root), [](const InputArea& area) {
      return area.hasTooltip() && area.width() > 0;
    });
    TEST_CHECK(tipped != nullptr);
    const auto at = sceneRect(*tipped);
    PointerEvent event{
        .type = PointerEvent::Type::Enter,
        .serial = 2000,
        .surface = rig.page().boundSurface()->wlSurface(),
        .sx = at.x + (at.width / 2),
        .sy = at.y + (at.height / 2)
    };
    rig.app->pointer(event);
    event.type = PointerEvent::Type::Motion;
    rig.app->pointer(event);
    const auto tooltip = [&] { return AppRig::find<TooltipPresenter>(const_cast<Node*>(root)); };
    rig.until([&] { return tooltip() != nullptr; });
    rig.frames(200ms);
    engine.delay(800, 800, 1);
    const int before = WaylandDesk::drawn();
    rig.key('a', 0, 'a');
    rig.frames(200ms); // ahead of the engine's answer
    TEST_CHECK(tooltip() == nullptr && WaylandDesk::drawn() > before);
    engine.delay(0, 0, 1);
  }
} // namespace

int main(int argc, char** argv) {
  // For windowDid. Read once, at the first event of a surface.
  TEST_CHECK(::setenv("LUCIOLE_IDLE_PROFILE", "1", 1) == 0);
  return runCases(
      argc, argv,
      {{"one-frame", oneFramePerCharacter},
       {"popup", aKeyWithAPopupUpdatesTheWindow},
       {"tooltip", aKeyHidesTheTooltip},
       {"engine-keys-1", engineKeys1},
       {"engine-keys-2", engineKeys2},
       {"engine-keys-3", engineKeys3},
       {"engine-following", engineFollowing},
       {"built-in-keys-1", builtInKeys1},
       {"built-in-keys-2", builtInKeys2},
       {"built-in-keys-3", builtInKeys3},
       {"built-in-following", builtInFollowing}}
  );
}
