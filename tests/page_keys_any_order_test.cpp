#include "garden_rig.h"
#include "incant/engine_path.h"
#include "late_engine.h"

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
// thrown away, renamed, made, opened or searched for. LUCIOLE_RANDOM_KEYS="first count length" runs others than the few
// that are run here, and LUCIOLE_RANDOM_TOLD=1 tells what there is after each step.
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

  class Run {
  public:
    Run(const LateEngine& engine, unsigned seed, std::size_t length)
        : m_engine(engine), m_random(seed), m_length(length), m_rig(m_files) {}

    // What went wrong, or nothing.
    std::string go() {
      m_rig.edit("bed.rs");
      slow();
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
      ++m_done[what.substr(0, what.find(' '))];
    }
    void slow() {
      constexpr std::array<int, 5> kDelays{0, 60, 200, 400, 900};
      const int delay = kDelays[among(kDelays.size())];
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
      const bool asked = m_asked;
      m_asked = asked && m_rig.page().popup();
      give();
      say(name);
      // The editor closes as asked before a key that comes at once, which is the list's then.
      m_lists = asked && m_rig.page().hasKeys();
      m_there = m_there || m_lists;
    }

    void step() {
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
        const bool leads = !m_rig.page().popup() && !m_rig.page().editorFocused();
        m_rig.key(XKB_KEY_Tab);
        say("Tab");
        arrives(leads);
      } else {
        openFolder();
      }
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
      const bool leads =
          m_asked || (!m_rig.page().popup() && (!m_rig.page().editorFocused() || m_rig.editor()->line().idle()));
      m_rig.key(XKB_KEY_Escape);
      m_asked = true;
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
      if (m_files.trashed() != 0) {
        m_wrong = "a file was thrown away";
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
    const Garden m_files;
    Rig m_rig;
    std::vector<std::string> m_names = m_files.before;
    std::string m_steps;
    std::string m_wrong;
    std::map<std::string, std::size_t> m_done;
    std::size_t m_risky = 0;
    bool m_asked = false; // the user asked to close the editor, and typed nothing since
    bool m_lists = false; // a key was the list's, which may do something with it
    bool m_there = false; // an act of the user led to the list, or to a field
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
  if (const char* const wanted = std::getenv("LUCIOLE_RANDOM_KEYS")) {
    std::istringstream(wanted) >> first >> count >> length;
  }
  unsigned wrong = 0;
  unsigned there = 0;
  std::size_t risky = 0;
  std::map<std::string, std::size_t> done;
  for (unsigned seed = first; seed < first + count; ++seed) {
    Run run(engine, seed, length);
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
  return 0;
}
