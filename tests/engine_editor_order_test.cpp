#include "engine_editor_rig.h"
#include "late_engine.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/input.h"
#include "ui/controls/name_list.h"

#include <array>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>

// Keys and commands that do not wait for each other, with an engine that answers late: they come to the same text, the
// same carets and the same picture as when each waits until the one before it is done.
namespace {
  using namespace luciole::test::engine;
  namespace incant = luciole::incant;
  using luciole::EditorLine;
  using Key = InputArea::KeyData;
  using Clock = std::chrono::steady_clock;

  constexpr std::uint32_t kCtrl = KeyMod::Ctrl;
  constexpr std::uint32_t kShift = KeyMod::Shift;

  constexpr std::string_view kSource = "use shapes::area;\n"
                                       "struct Circle { radius: u32 }\n"
                                       "impl Circle {\n"
                                       "    fn grow(&mut self, by: u32) {\n"
                                       "        self.radius += by;\n"
                                       "    }\n"
                                       "}\n"
                                       "fn main() {\n"
                                       "    let total = 1;\n"
                                       "    let tally = total + total;\n"
                                       "    if tally > 1 {\n"
                                       "        area(tally);\n"
                                       "    }\n"
                                       "\tprintln!(\"{}\",\ttotal);\n"
                                       "}\n";

  // What a user does next: a key, or something that has a name.
  constexpr std::uint32_t kNamed = 0x2000000; // above every key symbol's Unicode range used here
  struct Step {
    std::string name;
    Key key;
  };
  Step named(std::string name) { return {.name = std::move(name), .key = {.sym = kNamed, .pressed = true}}; }

  // What comes from elsewhere and not from a menu.
  const Step kDisk = named("saved and changed on disk");
  const Step kInputMethod = named("input method");
  const Step kNarrower = named("a narrow pane");
  const Step kWider = named("a wide pane");
  const Step kSmallTabs = named("tabs of 2");
  const Step kLargeTabs = named("tabs of 8");
  const std::array kFromElsewhere{kDisk, kInputMethod, kNarrower, kWider, kSmallTabs, kLargeTabs};

  // An editor in an application: a page that gives the keys to a menu or a dialog of the editor while one is open, as
  // PreviewEditController and BrowserPage do.
  struct Page : Rig {
    std::shared_ptr<EditorLine> line = std::make_shared<EditorLine>();
    std::vector<std::string> names; // of the steps that are no keys
    std::map<std::string, std::function<void()>> menu;
    std::vector<std::string> offered; // the labels of all menus so far
    std::optional<incant::Places> renaming;
    std::string newName;
    std::uint64_t renamed = 0; // the revision the places are for
    std::vector<std::uint32_t> back;
    std::vector<std::unique_ptr<Timer>> searches;
    std::string log;
    int searchTakes = 0; // milliseconds
    std::uint32_t tab = 4;
    std::size_t offers = 0;
    std::vector<std::size_t> dropped; // the steps that were for a window that did not open
    static constexpr int kWide = 700;
    static constexpr int kNarrow = 230; // most lines of the source are longer
    static constexpr float kPaneRows = 18.6F;

    explicit Page(::test::SceneCapture& capture, std::string_view content = kSource) : Rig(capture, content, "a.rs") {
      width = wrapsAll() ? kNarrow : kWide;
      dispatcher.setSceneRoot(nullptr);
      view.reset(); // before the next one takes the text
      view = std::make_unique<EngineEditorView>(*text, clipboard, line);
      view->setWrapped(wrapsAll());
      dispatcher.setSceneRoot(view.get());
      line->onKey = [this](const Key& key) { return route(key), true; };
      line->onText = [this](const TextInputEdit& edit) { return view->textInputApplyEdit(edit), true; };
      line->onGivenUp = [this](std::size_t count) {
        for (; count > 0; --count) {
          dropped.push_back(offers - count);
        }
      };
      auto& hooks = view->hooks;
      hooks.escape = [this] { log += "[escape]"; };
      hooks.saveRequested = [this] { log += "[save]"; };
      hooks.said = [this](const std::string& sentence) { log += std::format("[{}]", sentence); };
      hooks.focusWanted = [this](InputArea& area) { dispatcher.setFocus(&area); };
      hooks.wrapWanted = [this](bool on) { view->setWrapped(on); };
      hooks.jumping = [this](std::uint32_t from) { back.push_back(from); };
      hooks.mayGoBack = [this] { return !back.empty(); };
      hooks.goBack = [this] {
        view->goTo(back.back());
        back.pop_back();
      };
      hooks.menuWanted = [this](std::vector<std::vector<EditorCommand>> groups, LayoutRect) {
        for (auto& group : groups) {
          for (auto& command : group) {
            offered.push_back(command.label);
            if (command.enabled) {
              menu[command.label] = std::move(command.run);
            }
          }
        }
      };
      hooks.renameWanted = [this](incant::Places uses) {
        renaming = std::move(uses);
        newName.clear();
        renamed = text->revision();
      };
      // A search in other files, which finds one place, here the end of this text.
      hooks.declarationWanted = [this](const std::string& name) {
        log += std::format("[declaration of {}]", name);
        auto& timer = searches.emplace_back(std::make_unique<Timer>());
        timer->start(std::chrono::milliseconds(searchTakes), [this, turn = line->turn()] mutable {
          view->goToLine(turn, text->rows().lineCount - 1);
          turn = line->turn();
        });
      };
      (void)view->extend({
          .commands = {{
              .command = {.label = "Date", .shortcut = std::nullopt, .run = [this] { view->goTo(0); }},
              .key = {.sym = XKB_KEY_d, .modifiers = kCtrl | kShift},
              .mayRun = [] { return true; },
          }},
      });
      focus();
      // In rows, so that what the find bar covers is the same lines with every font.
      height = heightOf(kPaneRows);
      settle();
      select({caret(static_cast<std::uint32_t>(content.find("total + total")))});
    }

    void offerStep(const Step& step) {
      auto key = step.key;
      if (key.sym == kNamed) {
        key.utf32 = static_cast<std::uint32_t>(names.size());
        names.push_back(step.name);
      }
      ++offers;
      if (!line->keeps(key)) {
        route(key);
      }
    }

    void route(const Key& key) {
      if (key.sym == kNamed) {
        named(names[key.utf32]);
      } else if (!menu.empty()) {
        if (key.sym == XKB_KEY_Escape) {
          menu.clear();
        }
      } else if (renaming) {
        dialogKey(key);
      } else if (!view->key(key)) {
        log += std::format("[page got {:x}]", key.sym);
      }
    }

    void dialogKey(const Key& key) {
      if (key.sym == XKB_KEY_Return && !newName.empty()) {
        std::vector<std::uint32_t> starts;
        for (const auto& place : renaming->places) {
          starts.push_back(place.start);
        }
        if (renamed == text->revision()) {
          text->edit(request::changePlaces(renaming->name, newName, starts));
        } else {
          log += "[not renamed]";
        }
        renaming.reset();
      } else if (key.sym == XKB_KEY_Escape) {
        renaming.reset();
      } else if ((key.modifiers & kCtrl) == 0 && key.utf32 >= 0x20) {
        newName += static_cast<char>(key.utf32);
      }
    }

    // A pane has its size once two rounds went by with nothing on its way: the frames in them have asked for its rows.
    // How far a caret in view is moved by what comes before that is a matter of the rows there are by then.
    void resized(const EditorLine::Turn& turn, int calm) {
      if (calm < 2) {
        DeferredCall::callLater([this, turn, calm] {
          resized(turn, text->settled() && !text->laysOut() ? calm + 1 : 0);
        });
      }
    }

    // The bar goes by the widest line drawn so far, which hangs on the frames there were. With another tab the view
    // begins anew.
    void forgetWidest() {
      for (const auto cells : {tab + 1, tab}) {
        view->setTabWidth(cells);
        calm();
      }
    }

    void named(const std::string& name) {
      if (name == kDisk.name) {
        // After what was typed before it, as PreviewEditController::changedElsewhere().
        view->inLine([this](const EditorLine::Turn& turn) {
          text->content([this, turn](auto bytes) {
            TEST_CHECK(bytes.has_value());
            text->saved(text->revision());
            constexpr std::string_view kAdded = "// changed elsewhere\n";
            text->reload(bytes->starts_with(kAdded) ? bytes->substr(kAdded.size()) : std::string(kAdded) + *bytes);
            text->whenSettled([turn] {}); // as EngineEditSession::reload()
          });
        });
      } else if (name == kNarrower.name || name == kWider.name) {
        view->inLine([this, wanted = name == kWider.name ? kWide : kNarrow](const auto& turn) {
          width = wanted;
          resized(turn, 0);
        });
      } else if (name == kSmallTabs.name || name == kLargeTabs.name) {
        view->inLine([this, cells = name == kLargeTabs.name ? 8U : 2U](const auto& /*turn*/) {
          tab = cells;
          view->setTabWidth(tab);
        });
      } else if (name == kInputMethod.name) {
        TextInputEdit edit;
        edit.commitText = "\u00e9";
        view->textInputApplyEdit(edit);
      } else if (const auto at = menu.find(name); at != menu.end()) {
        const auto run = std::move(at->second);
        menu.clear();
        run();
      } else {
        menu.clear(); // it is not enabled, so the menu closes without it
      }
    }

    // All there is to come has come.
    void calm(std::source_location caller = std::source_location::current()) {
      const auto done = [&] {
        return view->settled()
            && line->idle()
            && std::ranges::none_of(searches, [](const auto& timer) { return timer->active(); });
      };
      // What a key starts from the main loop is seen in the next round only.
      for (int round = 0; round < 3; ++round) {
        const auto deadline = Clock::now() + std::chrono::seconds(30);
        do {
          settle(caller);
        } while (!done() && Clock::now() < deadline);
        luciole::test::check(done(), "the page is calm", caller);
      }
    }

    std::string state() {
      auto all = log;
      for (const auto& reason : refusals) {
        all += std::format("[refused: {}]", reason);
      }
      if (!menu.empty()) {
        all += " menu";
      }
      if (renaming) {
        all += std::format(" rename '{}' to '{}'", renaming->name, newName);
      }
      if (const auto* const list = view->places()) {
        all += std::format(" list '{}' at {} of {}", list->title(), list->selected(), list->shownCount());
        if (const auto* const field = list->filterArea()) {
          all += std::format(" field '{}'", dynamic_cast<const Input&>(*field->parent()).value());
        }
      }
      if (const auto* const list = view->names()) {
        all += std::format(" names {}", list->count());
        if (const auto marked = list->marked()) {
          all += std::format(" marked '{}'", list->item(*marked).text);
        }
      }
      if (const auto* const bar = view->findBar()) {
        all += std::format(" find '{}' '{}' {}", bar->query(), bar->replacement(), bar->outcome());
      }
      all += &view->keyArea() == &view->inputArea() ? " text" : " field";
      all += view->keyArea().focused() ? "" : " without the keyboard";
      for (const auto& selection : text->rows().selections) {
        all += std::format(" {}-{}", selection.anchor, selection.head);
      }
      all += std::format(" back {}", back.size());
      return all;
    }
  };

  struct Outcome {
    std::string content;
    std::string state;
    ::test::GlPixels pixels;
    std::vector<std::string> offered;
    std::vector<std::size_t> dropped;
    std::shared_ptr<Page> page;
    // A caret blinks, so what differs in one moment may be the same in another.
    bool operator==(Outcome& other) {
      if (content != other.content || state != other.state) {
        return false;
      }
      const auto until = Clock::now() + std::chrono::seconds(6); // a busy machine draws few of them
      const auto first = pixels.rgba;
      while (pixels.rgba != other.pixels.rgba && first != other.pixels.rgba && Clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        pixels = page->frame();
        other.pixels = other.page->frame();
      }
      return pixels.rgba == other.pixels.rgba || first == other.pixels.rgba;
    }
  };

  void tell(const std::string& what, const Outcome& slow, const Outcome& fast) {
    std::println(
        "{}\n  each waited for: {}\n{}\n  at once: {}\n{}", what, slow.state, slow.content, fast.state, fast.content
    );
    keep(slow.pixels, "engine-editor-order-waited", 1);
    keep(fast.pixels, "engine-editor-order-at-once", 1);
  }

  struct Pace {
    int most = 0; // milliseconds an answer takes
    unsigned seed = 0;
    bool waits = false; // for each step, with an engine that is not late
  };

  Outcome
  run(::test::SceneCapture& capture, const luciole::test::LateEngine& engine, const std::vector<Step>& steps, Pace pace,
      const std::vector<std::size_t>& without = {}) {
    engine.delay(0, 0, pace.seed);
    const auto shared = std::make_shared<Page>(capture);
    auto& page = *shared;
    page.calm();
    engine.delay(0, pace.waits ? 0 : pace.most, pace.seed);
    page.searchTakes = pace.waits ? 0 : pace.most / 2;
    std::mt19937 random(pace.seed);
    for (std::size_t i = 0; i < steps.size(); ++i) {
      if (std::ranges::contains(without, i)) {
        continue;
      }
      page.offerStep(steps[i]);
      if (pace.waits) {
        page.calm();
      } else if (random() % 3 == 0) { // the others come in one batch
        page.frame();
        if (random() % 3 == 0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(random() % 40));
        }
      }
    }
    page.calm();
    page.forgetWidest();
    Outcome all{
        .content = page.content(),
        .state = page.state(),
        .pixels = page.settle(),
        .offered = page.offered,
        .dropped = page.dropped,
        .page = shared
    };
    engine.delay(0, 0, pace.seed);
    return all;
  }

  Step key(std::string name, std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
    return {.name = std::move(name), .key = {.sym = sym, .utf32 = utf32, .modifiers = modifiers, .pressed = true}};
  }
  Step letter(char c) {
    const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
    return key(std::string(1, c), code, 0, code);
  }
  std::vector<Step> typed(std::string_view text) {
    std::vector<Step> steps;
    for (const char c : text) {
      steps.push_back(letter(c));
    }
    return steps;
  }
  std::vector<Step> operator+(std::vector<Step> steps, const std::vector<Step>& more) {
    steps.insert(steps.end(), more.begin(), more.end());
    return steps;
  }

  const Step kEnter = key("Enter", XKB_KEY_Return);
  const Step kEscape = key("Escape", XKB_KEY_Escape);
  const Step kTab = key("Tab", XKB_KEY_Tab);
  const Step kUp = key("Up", XKB_KEY_Up);
  const Step kDown = key("Down", XKB_KEY_Down);
  const Step kF12 = key("F12", XKB_KEY_F12);
  const Step kUses = key("Shift+F12", XKB_KEY_F12, kShift);
  const Step kRename = key("F2", XKB_KEY_F2);
  const Step kNames = key("Ctrl+Space", XKB_KEY_space, kCtrl); // a keyboard gives no character with it
  const Step kOutline = key("Ctrl+Shift+O", XKB_KEY_O, kCtrl | kShift);
  const Step kGoToLine = key("Ctrl+G", XKB_KEY_g, kCtrl);
  const Step kFind = key("Ctrl+F", XKB_KEY_f, kCtrl);
  const Step kFold = key("Ctrl+Shift+[", XKB_KEY_braceleft, kCtrl | kShift);
  const Step kWrap = named("Wrap Long Lines"); // in the menu
  const Step kMenu = key("Shift+F10", XKB_KEY_F10, kShift);

  // Every key the editor has for itself, some letters, and what comes from elsewhere.
  std::vector<Step> allSteps(const std::vector<std::string>& labels) {
    std::vector<Step> all{kEnter,  kEscape, kTab,     kUp,       kDown, kF12,  kUses,
                          kRename, kNames,  kOutline, kGoToLine, kFind, kFold, kMenu};
    all.append_range(kFromElsewhere);
    all.append_range(typed("ta1 (}2"));
    const auto add = [&](std::string name, std::uint32_t sym, std::uint32_t modifiers = 0) {
      all.push_back(key(std::move(name), sym, modifiers));
    };
    for (const auto& [name, sym] : std::initializer_list<std::pair<const char*, std::uint32_t>>{
             {"Left", XKB_KEY_Left},
             {"Right", XKB_KEY_Right},
             {"Up", XKB_KEY_Up},
             {"Down", XKB_KEY_Down},
             {"Home", XKB_KEY_Home},
             {"End", XKB_KEY_End},
             {"Page Up", XKB_KEY_Page_Up},
             {"Page Down", XKB_KEY_Page_Down},
             {"Backspace", XKB_KEY_BackSpace},
             {"Delete", XKB_KEY_Delete}
         }) {
      add(name, sym);
      add(std::format("Shift+{}", name), sym, kShift);
      add(std::format("Ctrl+{}", name), sym, kCtrl);
    }
    add("Shift+Tab", XKB_KEY_ISO_Left_Tab, kShift);
    add("F3", XKB_KEY_F3);
    add("Shift+F3", XKB_KEY_F3, kShift);
    add("Menu", XKB_KEY_Menu);
    add("Ctrl+Alt+-", XKB_KEY_minus, kCtrl | KeyMod::Alt);
    add("Ctrl+Shift+]", XKB_KEY_braceright, kCtrl | kShift);
    add("Ctrl+[", XKB_KEY_bracketleft, kCtrl);
    add("Ctrl+]", XKB_KEY_bracketright, kCtrl);
    add("Ctrl+/", XKB_KEY_slash, kCtrl);
    add("Ctrl+Shift+D", XKB_KEY_D, kCtrl | kShift);
    add("Ctrl+Shift+Z", XKB_KEY_Z, kCtrl | kShift);
    for (const char c : std::string_view("acdhsvxyz")) {
      add(std::format("Ctrl+{}", c), static_cast<std::uint32_t>(static_cast<unsigned char>(c)), kCtrl);
    }
    for (const auto& label : labels) {
      all.push_back(named(label)); // of a menu, if that is open
    }
    return all;
  }

  std::string written(const std::vector<Step>& steps) {
    std::string all;
    for (const auto& step : steps) {
      all += std::format("{}{}", all.empty() ? "" : ", ", step.name);
    }
    return all;
  }

  // The commands of the menu, by opening it.
  std::vector<std::string> menuLabels(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    auto labels = run(capture, engine, {kMenu}, {.waits = true}).offered;
    TEST_CHECK(labels.size() > 15 && std::ranges::contains(labels, "Date"));
    return labels;
  }

  // Steps that depend on an answer still to come, one way and the other.
  void waitsForAnswers(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    const auto x = letter('X');
    const std::vector<std::vector<Step>> all{
        {kF12, x},
        std::vector{kRename} + typed("sum") + std::vector{kEnter, x},
        {kUses, kDown, kEnter, x},
        {kEnter, letter('t'), letter('o'), kNames, kEnter},
        {letter('t'), kNames, kTab, x},
        {letter('t'), kNames, kDown, kEnter},
        {letter('t'), kNames, kDown, kEscape, x},
        std::vector{kOutline} + typed("grow") + std::vector{kEnter, x},
        std::vector{kGoToLine} + typed("5:9") + std::vector{kEnter, x},
        std::vector{kGoToLine} + typed("2") + std::vector{kEscape, x},
        std::vector{kFind} + typed("tal") + std::vector{kEscape, x},
        std::vector{kFind} + typed("tal") + std::vector{kEnter, kEnter, kEscape, x},
        std::vector{kFind} + typed("tal") + std::vector{kNames, letter('l'), kEscape, x},
        std::vector{kFind} + typed("tal") + std::vector{key("Ctrl+Shift+D", XKB_KEY_D, kCtrl | kShift), kEscape, x},
        {kFold, kDown, x},
        {kFold, x},
        {kFold, key("Left", XKB_KEY_Left), x},
        {kMenu, named("Go to Declaration"), x},
        {kMenu, named("Fold All"), kDown, x},
        std::vector{kMenu, named("Outline")} + typed("main") + std::vector{kEnter, x},
        {kOutline, kUp, kDisk, kEnter, x},
        {kOutline, letter('a'), key("Backspace", XKB_KEY_BackSpace), kEnter, x},
        {kOutline, letter(' '), kEnter, x},
        {letter('a'), kMenu, named("Find and Replace"), letter('('), letter('a')}, // scrolls to what is found first
        {kFold, kMenu, named("Find and Replace"), letter('('), letter('a')},       // and opens the fold it is in
        {kUses, kDown, kDisk, kEnter, x},
        {key("F3", XKB_KEY_F3), letter('('), kDisk, key("Backspace", XKB_KEY_BackSpace), kEscape, x},
        {key("F3", XKB_KEY_F3), letter('('), kDisk, letter('}'), kEscape, x},
        std::vector{kGoToLine, kDisk} + typed("16") + std::vector{kEnter, x},
        std::vector{kFind} + typed("tal") + std::vector{kDisk, kEnter, kEscape, x},
        {key("Ctrl+d", 'd', kCtrl), key("Ctrl+c", 'c', kCtrl), key("Down", XKB_KEY_Down), key("Ctrl+v", 'v', kCtrl), x},
        {key("Ctrl+d", 'd', kCtrl), key("Ctrl+c", 'c', kCtrl), key("Ctrl+v", 'v', kCtrl), key("Ctrl+v", 'v', kCtrl), x},
        {key("Ctrl+Home", XKB_KEY_Home, kCtrl), letter(' '), kF12, x}, // no name there
        // Keys that go by rows, once the engine was asked for those there are to be.
        {kNarrower, kMenu, kWrap, kDown, x},
        {kNarrower, kMenu, kWrap, key("End", XKB_KEY_End), x, kUp, x},
        {kNarrower, kMenu, kWrap, kFold, kDown, kDown, x},
        {kNarrower, kMenu, kWrap, kFold, key("Page Up", XKB_KEY_Page_Up), kDown,
         key("Ctrl+Shift+]", XKB_KEY_braceright, kCtrl | kShift), kDown, x},
        {kNarrower, kMenu, kWrap, kDown, kMenu, kWrap, kDown, x},
        {kNarrower, kMenu, kWrap, kFold, kMenu, kWrap, kDown, x},
        {kNarrower, kMenu, kWrap, kMenu, kWrap, kDown, x},
        {kNarrower, kFold, kMenu, kWrap, kDown, x},
        {kNarrower, kMenu, kWrap, kFold, key("Right", XKB_KEY_Right), kDown, x}, // opens it
        {kNarrower, kMenu, kWrap, kFold, kDown, key("Left", XKB_KEY_Left), kDown, x},
        {kMenu, kWrap, kNarrower, kDown, kWider, kDown, x},
        {kNarrower, kMenu, kWrap, key("Page Down", XKB_KEY_Page_Down), kLargeTabs, kUp, kSmallTabs, kUp, x},
        std::vector{kNarrower, kMenu, kWrap, kFold, kFind} + typed("tal") + std::vector{kEscape, x},
        std::vector{kNarrower, kMenu, kWrap, kFind}
            + typed("ta")
            + std::vector{kWider, letter('x'), kNarrower, kEscape, x},
    };
    for (const auto& steps : all) {
      auto slow = run(capture, engine, steps, {.waits = true});
      if (steps.back().name == "X" && !slow.content.contains('X')) {
        std::println("{} types nothing: {}", written(steps), slow.state);
        TEST_CHECK(false);
      }
      for (unsigned seed = 1; seed <= 2; ++seed) {
        auto fast = run(capture, engine, steps, {.most = 150, .seed = seed});
        const bool same = fast == slow;
        if (!same) {
          tell(written(steps), slow, fast);
        }
        TEST_CHECK(same);
      }
    }
  }

  // What is typed for a window that does not open is dropped, and the user is told.
  void dropsWhatNothingTakes(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    for (const auto& command : {kRename, kUses}) {
      const std::vector<Step> steps{key("Ctrl+End", XKB_KEY_End, kCtrl), command, letter('X'), kEnter};
      const auto fast = run(capture, engine, steps, {.most = 150, .seed = 1});
      TEST_CHECK(fast.content == kSource && fast.dropped == (std::vector<std::size_t>{2, 3}));
      TEST_CHECK(fast.state.contains("There is no name at the caret."));
      // Typed once that is known, it is for the text.
      const auto slow = run(capture, engine, steps, {.waits = true});
      TEST_CHECK(slow.content == std::string(kSource) + "X\n" && slow.dropped.empty());
    }
  }

  // What was given up is not done when the answer it waited for comes after all.
  void endsWhatIsGivenUp(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    Page page(capture);
    const auto before = page.content();
    const auto selected = page.text->rows().selections;
    page.clipboard.text = "Z";
    page.clipboard.hold = true;
    page.offerStep(key("Ctrl+v", 'v', kCtrl));
    page.line->giveUp();
    page.clipboard.answer();
    page.calm();
    TEST_CHECK(page.content() == before);
    TEST_CHECK(page.dropped == std::vector<std::size_t>{0}); // the paste is told of, as a waiting key is
    engine.delay(200, 200, 1);
    page.offerStep(letter('X'));
    page.offerStep(key("Ctrl+d", 'd', kCtrl)); // which goes by the text there is then
    TEST_CHECK(page.dropped.size() == 1 && !page.view->settled());
    page.line->giveUp();
    page.calm();
    engine.delay(0, 0, 1);
    TEST_CHECK((page.dropped == std::vector<std::size_t>{0, 2}));
    TEST_CHECK(page.text->rows().selections == std::vector{caret(selected.front().head + 1)});
  }

  // The answer that a key waits for is there, and its turn comes with the next round of the main loop: a place asked
  // for in between comes after it.
  void goesAfterWhatWaits(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    Page page(capture);
    engine.delay(200, 200, 1);
    page.offerStep(letter('X'));
    page.offerStep(key("Ctrl+d", 'd', kCtrl));
    while (!page.text->settled()) {
      g_main_context_iteration(nullptr, FALSE);
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    engine.delay(0, 0, 1);
    page.view->goTo(0);
    page.calm();
    TEST_CHECK(page.text->rows().selections == std::vector{caret(0)});
  }

  // Steps in any order. LUCIOLE_RANDOM_KEYS="first count length most" runs others than the few that are run here.
  void anyOrder(::test::SceneCapture& capture, const luciole::test::LateEngine& engine) {
    unsigned first = 1;
    unsigned count = 24;
    std::size_t length = 14;
    int most = 40;
    if (const char* const wanted = std::getenv("LUCIOLE_RANDOM_KEYS")) {
      std::istringstream(wanted) >> first >> count >> length >> most;
    }
    const auto known = allSteps(menuLabels(capture, engine));
    unsigned wrong = 0;
    std::size_t given = 0;
    std::map<std::string, std::size_t> done;
    for (unsigned seed = first; seed < first + count; ++seed) {
      std::mt19937 random(seed);
      std::vector<Step> steps;
      while (steps.size() < length) {
        steps.push_back(known[random() % known.size()]);
        if (steps.back().key.sym != kNamed) {
          continue;
        }
        if (!std::ranges::contains(kFromElsewhere, steps.back().name, &Step::name)) {
          steps.insert(steps.end() - 1, kMenu); // for the command to be there
        }
      }
      for (const auto& step : steps) {
        ++done[step.name];
      }
      std::optional<std::pair<Outcome, Outcome>> last; // that differed
      std::vector<Step> shown;
      const auto differs = [&](const std::vector<Step>& steps) {
        auto fast = run(capture, engine, steps, {.most = most, .seed = seed});
        auto slow = run(capture, engine, steps, {.waits = true}, fast.dropped);
        given += fast.dropped.size();
        if (slow == fast) {
          return false;
        }
        last.emplace(std::move(slow), std::move(fast));
        shown = steps;
        return true;
      };
      if (!differs(steps)) {
        continue;
      }
      ++wrong;
      // What is left when no step can go shows what is wrong.
      for (std::size_t i = 0; wrong <= 8 && i < steps.size();) {
        auto fewer = steps;
        fewer.erase(fewer.begin() + static_cast<std::ptrdiff_t>(i));
        if (differs(fewer)) {
          steps = std::move(fewer);
        } else {
          ++i;
        }
      }
      const auto& [slow, fast] = *last;
      const auto* const what = slow.state != fast.state ? "the state"
          : slow.content != fast.content                ? "the text"
                                                        : "the picture";
      tell(std::format("seed {}, {}: {}", seed, what, written(shown)), slow, fast);
    }
    std::println(
        "{} of {} random runs of {} steps of {} kinds differ, {} steps dropped with a notice", wrong, count, length,
        done.size(), given
    );
    TEST_CHECK(wrong == 0);
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  const luciole::test::LateEngine engine;
  if (std::getenv("LUCIOLE_RANDOM_KEYS") == nullptr) {
    waitsForAnswers(*capture, engine);
    dropsWhatNothingTakes(*capture, engine);
    endsWhatIsGivenUp(*capture, engine);
    goesAfterWhatWaits(*capture, engine);
  }
  anyOrder(*capture, engine);
  return 0;
}
