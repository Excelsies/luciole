#include "garden_rig.h"
#include "incant/engine_path.h"
#include "late_engine.h"
#include "ui/browser/places_sidebar.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <print>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// A user who edits a file, goes to others and presses anything in any order, while the engine answers late and files
// become ones that cannot be edited. Until an act of theirs leads to the file list, nothing happens to a file: none is
// thrown away, brought back, renamed, made, opened or searched for. LUCIOLE_RANDOM_KEYS="first count length delay" runs
// others than the few that are run here, with an engine that takes at most so many milliseconds, and
// LUCIOLE_RANDOM_TOLD=1 tells what there is after each step.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  // Has a file be one that cannot be edited.
  struct Spoil {
    const char* name;
    std::function<void(const Garden& files, const std::string& file)> make;
  };
  const std::array<Spoil, 8>& spoils() {
    static const std::array<Spoil, 8> all{{
        {"read-only",
         [](const Garden& files, const std::string& file) { (void)::chmod((files.folder / file).c_str(), 0444); }},
        {"second name",
         [](const Garden& files, const std::string& file) {
           std::error_code ignored;
           fs::create_hard_link(files.folder / file, files.home / ("other-" + file), ignored);
         }},
        {"link",
         [](const Garden& files, const std::string& file) {
           const auto other = files.home / ("target-" + file);
           fs::rename(files.folder / file, other);
           fs::create_symlink(other, files.folder / file);
         }},
        {"gone", [](const Garden& files, const std::string& file) { fs::remove(files.folder / file); }},
        {"locked",
         [](const Garden& files, const std::string& file) { (void)::chmod((files.folder / file).c_str(), 0); }},
        {"key",
         [](const Garden& files, const std::string& file) {
           files.write(file, "-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----\n");
         }},
        {"no text",
         [](const Garden& files, const std::string& file) { files.write(file, std::string("\0\1\2\0wa", 6)); }},
        {"too large", [](const Garden& files, const std::string& file) {
           fs::resize_file(files.folder / file, std::uintmax_t{3} << 30U);
         }},
    }};
    return all;
  }

  // With lines to break, where they are.
  const Garden& planted(const Garden& files) {
    if (wrapsAll()) {
      files.write("bed.rs", std::string(kBed) + kLongBed + kLongBed);
      files.write("plant.rs", std::string(kPlant) + kLongBed);
    }
    return files;
  }

  class Run {
  public:
    Run(const LateEngine& engine, unsigned seed, std::size_t length, int most)
        : m_engine(engine), m_random(seed), m_length(length), m_most(most), m_files(seed % 4 == 3),
          m_rig(planted(m_files)) {}

    // What went wrong, or nothing.
    std::string go() {
      if (among(2) == 0) {
        m_rig.choose("tools.txt"); // which Undo would bring back
        m_rig.remove();
        m_rig.until([&] { return m_files.trashed() == 1; });
        m_rig.frames(300ms);
        m_trashed = 1;
        m_names = m_files.names();
        say("undoable");
      }
      m_rig.edit("bed.rs");
      TEST_CHECK(m_rig.editor()->wrapped() == wrapsAll());
      slow();
      if (wrapsAll() && among(2) == 0) {
        wrap();
      }
      if (among(4) != 0) {
        m_rig.key(XKB_KEY_F12);
        say("F12");
      }
      const std::size_t spoilt = among(8);
      for (std::size_t i = 0; i < m_length && m_wrong.empty() && !m_there; ++i) {
        if (i == spoilt) {
          spoil();
        }
        step();
        if (std::getenv("LUCIOLE_RANDOM_TOLD") != nullptr) {
          std::println("{}\n    {}", m_steps.substr(m_steps.rfind(',') + 1), m_rig.says());
        }
        look();
      }
      m_engine.delay(0, 0, 1);
      if (m_wrong.empty() && !m_lists) {
        m_rig.frames(300ms);
        look();
        std::vector<std::string> names = m_files.names();
        if (names != m_names && m_wrong.empty()) {
          m_wrong = std::format("the folder holds {}", names);
        }
      }
      return m_wrong;
    }
    const std::string& steps() const { return m_steps; }
    std::size_t risky() const { return m_risky; }
    bool there() const { return m_there; }
    std::map<std::string, std::size_t>& done() { return m_done; }

  private:
    std::size_t among(std::size_t count) { return m_random() % count; }
    void say(const std::string& what) {
      m_steps += (m_steps.empty() ? "" : ", ") + what;
      m_composes = what == "dead";
      ++m_done[what.substr(0, what.find(' '))];
    }
    void slow() {
      constexpr std::array<int, 5> kDelays{0, 60, 200, 400, 900};
      const int delay = std::min(kDelays[among(kDelays.size())], m_most);
      m_engine.delay(delay / 2, delay, m_random());
      say(std::format("delay {}", delay));
    }
    void spoil() {
      const std::string file = among(4) == 0 ? "bed.rs" : "plant.rs";
      std::error_code ignored;
      if (!fs::is_regular_file(fs::symlink_status(m_files.folder / file, ignored))) {
        return;
      }
      const auto& way = spoils()[among(spoils().size())];
      way.make(m_files, file);
      m_names = m_files.names();
      say(std::format("spoil {} {}", file, way.name));
    }

    void press(std::uint32_t sym, std::uint32_t modifiers, std::uint32_t utf32, const std::string& name) {
      typed([&] { m_rig.key(sym, modifiers, utf32); }, name);
    }
    void typed(const std::function<void()>& give, const std::string& name) {
      // One that the list would do something with, and that it must not get.
      m_risky += m_rig.page().popup() || m_rig.page().editorFocused() ? 0 : 1;
      // A key may answer the question that Escape asked for a while ago, as a click on a button does.
      const bool asked = m_asked || m_rig.asks();
      m_asked = asked && m_rig.page().popup();
      give();
      say(name);
      // The editor closes as asked before a key that comes at once, which is the list's then.
      m_lists = asked && m_rig.page().hasKeys();
      m_there = m_there || m_lists;
    }

    void step() {
      if (among(4) == 0) {
        other();
        return;
      }
      const auto kind = among(100);
      if (kind < 45) {
        struct Key {
          const char* name;
          std::uint32_t sym;
          std::uint32_t modifiers = 0;
        };
        constexpr Key kKeys[]{
            {"Delete", XKB_KEY_Delete},
            {"Delete", XKB_KEY_Delete},
            {"Return", XKB_KEY_Return},
            {"Return", XKB_KEY_Return},
            {"F2", XKB_KEY_F2},
            {"BackSpace", XKB_KEY_BackSpace},
            {"Down", XKB_KEY_Down},
            {"Up", XKB_KEY_Up},
            {"Right", XKB_KEY_Right},
            {"Ctrl+A", XKB_KEY_a, kCtrl},
            {"Ctrl+F", XKB_KEY_f, kCtrl},
            {"Ctrl+N", XKB_KEY_N, kCtrl | KeyMod::Shift},
            {"Shift+Delete", XKB_KEY_Delete, KeyMod::Shift},
        };
        const auto& key = kKeys[among(std::size(kKeys))];
        press(key.sym, key.modifiers, 0, key.name);
      } else if (kind < 53) {
        press(XKB_KEY_x, 0, 'x', "x");
      } else if (kind < 60) {
        typed([&] { m_rig.compose("y"); }, "text");
      } else if (kind < 70) {
        const std::pair<const char*, std::pair<std::uint32_t, std::uint32_t>> commands[]{
            {"F12", {XKB_KEY_F12, 0}},
            {"F12", {XKB_KEY_F12, 0}},
            {"back", {XKB_KEY_minus, kCtrl | kAlt}},
            {"back", {XKB_KEY_minus, kCtrl | kAlt}},
            {"uses", {XKB_KEY_F12, KeyMod::Shift}},
            {"outline", {XKB_KEY_O, kCtrl | KeyMod::Shift}},
            {"save", {XKB_KEY_s, kCtrl}},
        };
        const auto& [name, key] = commands[among(std::size(commands))];
        press(key.first, key.second, 0, name);
      } else if (kind < 82) {
        click();
      } else if (kind < 92) {
        const auto time = among(4) == 0 ? 600ms : std::chrono::milliseconds(among(120));
        m_rig.frames(time);
        say(std::format("wait {}", time.count()));
      } else if (kind < 94) {
        slow();
      } else if (kind == 94) {
        killEngines();
        say("kill");
      } else if (kind < 97) {
        escape();
      } else if (kind == 97) {
        const bool leads = m_asked || (!m_rig.page().popup() && !m_rig.page().editorFocused());
        m_rig.key(XKB_KEY_Tab);
        say("Tab");
        arrives(leads);
      } else {
        openFolder();
      }
    }

    // What is done less often.
    void other() {
      const auto kind = among(wrapsAll() ? 20 : 18);
      if (kind == 0) {
        press(XKB_KEY_z, kCtrl, 0, "undo");
      } else if (kind == 1) {
        press(XKB_KEY_Menu, 0, 0, "menu");
      } else if (kind == 2) {
        press(XKB_KEY_f, kCtrl, 0, "find");
        typed([&] { m_rig.type("wat"); }, "wat");
      } else if (kind == 3) {
        typed([&] { m_rig.type("wa"); }, "wa");
        press(XKB_KEY_space, kCtrl, 0, "complete");
      } else if (kind == 4) {
        hold();
      } else if (kind == 5) {
        auto* const surface = m_rig.page().boundSurface()->wlSurface();
        m_rig.app->focus(surface, false);
        m_rig.frames(std::chrono::milliseconds(among(60)));
        m_rig.app->focus(surface, true);
        say("away");
      } else if (kind < 8) {
        typed(
            [&] {
              InputDispatcher::noteKeyPress(XKB_KEY_dead_acute);
              m_rig.app->keyboard({.sym = XKB_KEY_dead_acute, .utf32 = 0xb4, .pressed = true, .preedit = true});
            },
            "dead"
        );
        if (among(2) == 0) {
          escape();
        }
      } else if (m_rig.page().popup()) {
        return; // what follows is a press or a command of the page, which such a one has first
      } else if (kind == 8) {
        press(among(2) == 0 ? XKB_KEY_2 : XKB_KEY_4, kCtrl, 0, "view");
      } else if (kind < 11) {
        if (!std::exchange(m_opening, !m_opening)) {
          // As a press on a drive.
          m_rig.context().opensFolder();
          m_rig.context().dispatcher().setFocus(m_rig.list()->focusArea());
          say("opens");
        } else if (among(3) != 0) {
          m_rig.context().folderSettled();
          say("fails");
        } else {
          m_rig.context().browser().open(Location::fromPath((m_files.folder / "shed").native()));
          say("comes");
          m_there = true;
        }
      } else if (kind < 13) {
        menuOfOthers();
      } else if (kind < 18) {
        inText(kind);
      } else {
        wrap();
      }
    }

    // The editor's menu may come late, or not at all.
    void wrap() {
      press(XKB_KEY_Menu, 0, 0, "menu");
      if (m_lists || m_there) {
        return;
      }
      for (auto left = among(150); left > 0 && !m_rig.page().popup(); --left) {
        m_rig.frames(10ms);
      }
      m_rig.frames(); // so that its rows have their places
      if (m_rig.context().activePopup().kind() == ActivePopup::Kind::Menu && m_rig.pressWrap()) {
        say("wrap");
      }
      arrives(m_asked);
    }

    void hold() {
      constexpr std::uint32_t kHeld[]{XKB_KEY_Delete, XKB_KEY_Return, XKB_KEY_Down, XKB_KEY_BackSpace, XKB_KEY_F2};
      const auto sym = kHeld[among(std::size(kHeld))];
      typed(
          [&] {
            InputDispatcher::noteKeyPress(sym);
            for (int i = 0; i < 8 && !(m_asked && m_rig.page().hasKeys()); ++i) {
              m_rig.app->keyboard({.sym = sym, .pressed = true, .repeat = i > 0});
              m_rig.frames(i % 2 == 0 ? 0ms : 10ms);
            }
            m_rig.app->keyboard({.sym = sym, .pressed = false});
          },
          "hold"
      );
    }

    // The menu of the application, or one of the sidebar, right after keys for a list of the editor's.
    void menuOfOthers() {
      const bool outline = among(2) == 0;
      press(outline ? XKB_KEY_O : XKB_KEY_space, outline ? kCtrl | KeyMod::Shift : kCtrl, 0, "list");
      for (std::size_t downs = among(6); downs > 0; --downs) {
        press(XKB_KEY_Down, 0, 0, "Down");
      }
      press(XKB_KEY_Return, 0, 0, "Return");
      if (m_lists || m_there || m_rig.page().popup()) {
        return;
      }
      const auto* const sidebar = AppRig::find<PlacesSidebar>(m_rig.page().root()->parent());
      if (sidebar != nullptr && among(2) == 0) {
        const auto place = sceneRect(*sidebar);
        m_rig.press(place.x + (place.width / 2), place.y + 20 + static_cast<float>(among(200)), false, BTN_RIGHT);
        say("sidebar-menu");
      } else {
        m_rig.press(1054, 70);
        say("app-menu");
      }
      const auto shown = m_rig.context().activePopup().generation();
      const auto kind = m_rig.context().activePopup().kind();
      for (auto left = among(90); left > 0 && shown == m_rig.context().activePopup().generation(); --left) {
        m_rig.frames(10ms);
      }
      if (kind != ActivePopup::Kind::Menu || !m_rig.page().popup()) {
        // There was none, or it went with a setting that changed, as the size of the preview.
      } else if (shown != m_rig.context().activePopup().generation()) {
        m_wrong = std::format(
            "a menu of others went, and {} is there", static_cast<int>(m_rig.context().activePopup().kind())
        );
      } else {
        m_rig.key(XKB_KEY_Escape); // its own at once
        if (m_rig.page().popup()) {
          m_wrong = "Escape does not close a menu";
        }
      }
      arrives(m_asked);
    }

    void inText(std::size_t kind) {
      const auto* const content = m_rig.slot() != nullptr ? m_rig.slot()->content() : nullptr;
      if (content == nullptr) {
        return;
      }
      const auto area = sceneRect(*content);
      const auto within = [&](float from, float size) {
        return from + 5 + static_cast<float>(among(static_cast<std::size_t>(std::max(size - 10, 1.0F))));
      };
      const float x = within(area.x, area.width);
      const float y = within(area.y, area.height);
      if (kind == 13) {
        m_rig.press(x, y, false, BTN_MIDDLE);
        say("middle");
      } else if (kind == 14) {
        m_rig.press(x, y, false, BTN_RIGHT);
        say("right");
      } else if (kind == 15) {
        const auto list = sceneRect(*m_rig.list());
        m_rig.drag(x, y, list.x + 60, list.y + 40 + static_cast<float>(among(90)));
        say("drag");
      } else if (kind == 16) {
        m_rig.drag(x, y, x, y, BTN_LEFT, [&] {
          m_rig.remove();
          m_rig.key(XKB_KEY_Return);
        });
        say("press-and-keys");
      } else {
        m_rig.press(x, y);
        say("text");
      }
      arrives(m_asked);
    }

    // A press in the popup, or anywhere in the window but on buttons that open, throw away or make files.
    void click() {
      if (m_rig.page().popup()) {
        auto* const scene = m_rig.context().activePopup().scene();
        std::vector<Button*> buttons;
        collect(scene, buttons);
        if (buttons.empty()) {
          return;
        }
        auto* const chosen = buttons[among(buttons.size())];
        m_asked = true; // an answer may end the editing that Escape asked about
        say(std::format("answer '{}'", chosen->label() != nullptr ? chosen->label()->text() : std::string()));
        m_rig.click(*chosen, true);
        return;
      }
      const auto* const slot = m_rig.slot();
      const bool inSlot = slot != nullptr && among(3) != 0;
      const auto area = inSlot ? sceneRect(*slot) : LayoutRect{0, 0, 1080, 720};
      const float x = area.x + static_cast<float>(among(static_cast<std::size_t>(std::max(area.width, 1.0F))));
      const float y = area.y + static_cast<float>(among(static_cast<std::size_t>(std::max(area.height, 1.0F))));
      if (const auto* const sidebar = AppRig::find<PlacesSidebar>(m_rig.page().root()->parent())) {
        const auto places = sceneRect(*sidebar);
        if (!inSlot && x < places.x + places.width) {
          return; // which opens a folder
        }
      }
      std::vector<Button*> buttons;
      collect(m_rig.page().root()->parent() != nullptr ? m_rig.page().root()->parent() : m_rig.page().root(), buttons);
      for (const auto* const each : buttons) {
        const auto at = sceneRect(*each);
        const bool hit = x >= at.x && x < at.x + at.width && y >= at.y && y < at.y + at.height;
        if (hit && (slot == nullptr || !within(*each, *slot) || each == &slot->openButton())) {
          return;
        }
      }
      if (slot != nullptr) {
        const auto stop = sceneRect(slot->stopEditingButton());
        m_asked = m_asked || (x >= stop.x && x < stop.x + stop.width && y >= stop.y && y < stop.y + stop.height);
      }
      const auto list = sceneRect(*m_rig.list());
      const bool onList = x >= list.x && x < list.x + list.width && y >= list.y && y < list.y + list.height;
      m_rig.press(x, y);
      say(std::format("click {} {}{}", x, y, onList ? " list" : ""));
      const auto* const focused = m_rig.context().dispatcher().focusedArea();
      const bool field = focused != nullptr && focused->textInputClient() != nullptr;
      if (field && !m_rig.page().editorFocused() && focused != m_rig.list()->focusArea()) {
        m_there = true; // a field in the window has what is typed next
        return;
      }
      const bool byDivider = x > list.x + list.width - 8; // which can be dragged
      if (onList && !byDivider && !m_rig.page().popup() && !m_rig.page().hasKeys()) {
        m_wrong = "a press on the list does not lead there";
      }
      arrives(onList || m_asked);
    }

    void escape() {
      // To the list, unless the editor has it stand behind what waits. A window that was closed right before is there
      // until the main loop goes on.
      const bool composes = m_composes && !m_rig.page().popup() && m_rig.page().editorFocused();
      const bool leads = !composes
          && (m_asked || (!m_rig.page().popup() && (!m_rig.page().editorFocused() || m_rig.editor()->line().idle())));
      m_rig.key(XKB_KEY_Escape);
      m_asked = !composes;
      say("Escape");
      arrives(leads);
    }

    // The keys that come before the folder is shown are for nobody.
    void openFolder() {
      if (m_rig.page().popup()) {
        return;
      }
      m_rig.key(XKB_KEY_Up, kAlt);
      say("up");
      for (int i = 0; i < 3; ++i) {
        m_rig.remove();
        m_rig.key(XKB_KEY_Return);
      }
      m_there = true;
    }

    // The page has the keys now, if anything led there.
    void arrives(bool leads) {
      if (m_wrong.empty() && m_rig.page().hasKeys()) {
        m_there = true;
        if (!leads) {
          m_wrong = "the list has the keys, and nothing led there";
        }
      }
    }

    void look() {
      if (!m_wrong.empty() || m_lists) {
        return;
      }
      using enum ActivePopup::Kind;
      const auto popup = m_rig.context().activePopup().kind();
      if (m_files.trashed() != m_trashed) {
        m_wrong = "a file was thrown away, or brought back";
      } else if (fs::exists(m_files.opened())) {
        m_wrong = "a file was opened";
      } else if (!m_rig.context().browser().searchQuery().empty()) {
        m_wrong = "something was searched for";
      } else if (popup != None && popup != Menu && popup != SaveChanges && popup != Uses && popup != RenameUses) {
        m_wrong = std::format("popup {} is open", static_cast<int>(popup));
      } else if (!m_there) {
        arrives(m_asked);
      }
    }

    static bool within(const Node& node, const Node& tree) {
      for (const auto* at = &node; at != nullptr; at = at->parent()) {
        if (at == &tree) {
          return true;
        }
      }
      return false;
    }
    static void collect(Node* under, std::vector<Button*>& into) {
      if (under == nullptr || !under->visible()) {
        return;
      }
      if (auto* const button = dynamic_cast<Button*>(under)) {
        into.push_back(button);
      }
      for (const auto& child : under->children()) {
        collect(child.get(), into);
      }
    }

    const LateEngine& m_engine;
    std::mt19937 m_random;
    std::size_t m_length;
    int m_most;
    const Garden m_files;
    Rig m_rig;
    std::vector<std::string> m_names = m_files.before;
    std::string m_steps;
    std::string m_wrong;
    std::map<std::string, std::size_t> m_done;
    std::size_t m_risky = 0;
    std::size_t m_trashed = 0;
    bool m_opening = false;  // a folder that the user asked for is on its way
    bool m_composes = false; // the last key begins a letter
    bool m_asked = false;    // the user asked to close the editor, and typed nothing since
    bool m_lists = false;    // a key was the list's, which may do something with it
    bool m_there = false;    // an act of the user led to the list, or to a field
  };
  // A key that does reach the list has to show, after any number of runs. Else all of them say nothing.
  void showsWhatTheListDoes() {
    const Garden files;
    Rig rig(files);
    rig.choose("bed.rs");
    rig.frames();
    rig.key(XKB_KEY_Return);
    rig.until([&] { return fs::exists(files.opened()); });
    rig.choose("tools.txt");
    rig.frames();
    rig.remove();
    rig.until([&] { return files.trashed() == 1; });
    TEST_CHECK(!files.untouched());
  }
} // namespace

int main() {
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  const LateEngine engine;
  unsigned first = 1;
  unsigned count = 30;
  std::size_t length = 30;
  int most = 900;
  if (const char* const wanted = std::getenv("LUCIOLE_RANDOM_KEYS")) {
    std::istringstream(wanted) >> first >> count >> length >> most;
  }
  unsigned wrong = 0;
  unsigned there = 0;
  std::size_t risky = 0;
  std::map<std::string, std::size_t> done;
  for (unsigned seed = first; seed < first + count; ++seed) {
    Run run(engine, seed, length, most);
    const auto what = run.go();
    if (!what.empty()) {
      ++wrong;
      std::println("seed {}: {}, after {}", seed, what, run.steps());
    }
    there += run.there() ? 1 : 0;
    risky += run.risky();
    for (const auto& [name, times] : run.done()) {
      done[name] += times;
    }
  }
  std::println(
      "random runs {} from seed {}: {} wrong; {} went to the list, {} keys came while nobody had them", count, first,
      wrong, there, risky
  );
  for (const auto& [name, times] : done) {
    std::print("{} {}, ", name, times);
  }
  std::println();
  showsWhatTheListDoes();
  TEST_CHECK(wrong == 0);
  TEST_CHECK(!wrapsAll() || count < 30 || done["wrap"] >= 5);
  return 0;
}
