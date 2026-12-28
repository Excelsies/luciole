#include "app/page/preview_edit_engine.h"
#include "app/page/project_uses.h"
#include "cpu_budget.h"
#include "engine_editor_wrap_rig.h"
#include "fs/background_job.h"
#include "temp_folder.h"
#include "ui/controls/find_bar.h"

#include <format>
#include <fstream>
#include <malloc.h>
#include <sys/resource.h>

// What open editors cost: memory before, with and after them, processor time while nothing happens, and bytes written
// while someone types. With LUCIOLE_MEASURE set it idles for ten seconds and types for a minute, otherwise for less.
using namespace luciole::test::engine;
using namespace luciole;

namespace {
  using Clock = std::chrono::steady_clock;

  // One number of a file in /proc, or 0.
  std::size_t numberIn(const std::string& file, std::string_view name) {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
      if (line.starts_with(name)) {
        return std::stoul(line.substr(line.find_first_of("0123456789")));
      }
    }
    return 0;
  }

  // Kilobytes that only this process holds.
  std::size_t memory(const std::string& process = "self") {
    const auto file = "/proc/" + process + "/smaps_rollup";
    return numberIn(file, "Private_Dirty") + numberIn(file, "Private_Clean");
  }

  double seconds(const rusage& used) {
    const auto of = [](const timeval& time) {
      return static_cast<double>(time.tv_sec) + (static_cast<double>(time.tv_usec) / 1e6);
    };
    return of(used.ru_utime) + of(used.ru_stime);
  }

  double processorTime() {
    rusage used{};
    (void)::getrusage(RUSAGE_SELF, &used);
    return seconds(used);
  }

  // Processor seconds of another process.
  double processorTime(int pid) {
    std::ifstream in(std::format("/proc/{}/stat", pid));
    std::string text((std::istreambuf_iterator<char>(in)), {});
    text.erase(0, text.rfind(')') + 2);
    std::size_t at = 0;
    double ticks = 0;
    for (int field = 3; field <= 15; ++field) {
      const auto end = text.find(' ', at);
      ticks += field >= 14 ? std::stod(text.substr(at, end - at)) : 0;
      at = end + 1;
    }
    return ticks / static_cast<double>(::sysconf(_SC_CLK_TCK));
  }

  std::string source(std::size_t size) {
    std::string text;
    for (int i = 0; text.size() < size; ++i) {
      text += std::format("    let value_{} = compute(\"{}\", {}); // a remark about it\n", i, i, i * 7);
    }
    return text;
  }

  // One editor as the preview holds it, drawn offscreen.
  struct Editor {
    ::test::SceneCapture& capture;
    MemoryClipboard clipboard;
    std::shared_ptr<incant::Engine> engine;
    EngineEditSession session;
    std::unique_ptr<Node> node;
    EngineEditorView* view = nullptr;
    int width = 1000;

    Editor(::test::SceneCapture& rig, std::string text, std::string_view name = "a.rs")
        : capture(rig), engine(incant::Engine::shared(program().value()).value()), session(engine) {
      bool opened = false;
      session.open(name, std::move(text), [&](auto result) { opened = result.has_value(); });
      Rig::until([&] { return opened; });
      node = session.makeView(clipboard, {});
      view = static_cast<EngineEditorView*>(node.get());
      draw();
    }

    void frame() {
      view->update();
      (void)capture.capture(*view, width, 800, 1);
    }
    void draw() {
      Rig::until([&] {
        frame();
        return view->settled() && std::ranges::all_of(session.text().rows().rows, &incant::Row::colored);
      });
    }

    void type(char c) {
      const auto code = c == '\n' ? std::uint32_t{XKB_KEY_Return} : static_cast<std::uint32_t>(c);
      TEST_CHECK(view->key({.sym = code, .utf32 = code, .modifiers = 0, .pressed = true}));
    }
  };

  // Once the recovery copy holds the last text, no timer is left: nothing changes, so nothing is due.
  void waitUntilNothingDue(const Editor& editor) {
    Rig::until([&] {
      const int due = TimerManager::instance().pollTimeoutMs();
      return editor.session.copiedBytes() > 0 && (due < 0 || due > 5000); // -1: no timer at all
    });
  }

  void settleMemory() {
    Rig::pump();
    waitForBackgroundJobs();
    Rig::pump();
    (void)::malloc_trim(0); // what is measured is what is held, not what malloc keeps for later
  }

  void costsLittle(::test::SceneCapture& capture) {
    const bool full = std::getenv("LUCIOLE_MEASURE") != nullptr;
    constexpr std::size_t kSize = 1'000'000;
    const auto show = [](std::string_view what, std::size_t ours, std::size_t engine, std::size_t texture) {
      std::println(
          "{:<28} {:6} kB here, {:6} kB in the engine, {:4} kB of textures", what, ours, engine, texture / 1024
      );
    };
    {
      const Editor first(capture, "fn main() {}\n"); // the fonts and the drawing programs are loaded once
    }
    settleMemory();
    const auto before = memory();
    show("before", before, 0, 0);
    {
      const Editor large(capture, source(kSize)); // the first large text leaves something behind, the others do not
    }
    settleMemory();
    const auto closedOnce = memory();
    show("one opened and closed", closedOnce, 0, 0);

    std::vector<std::unique_ptr<Editor>> open;
    std::size_t one = 0;
    int pid = 0;
    for (int i = 0; i < 5; ++i) {
      open.push_back(std::make_unique<Editor>(capture, source(kSize)));
      settleMemory();
      if (i == 0) {
        one = memory();
        pid = open.front()->engine->pid();
        show("one 1 MB file", one, memory(std::to_string(pid)), open.front()->view->textureBytes());
      }
    }
    const auto five = memory();
    show("five 1 MB files", five, memory(std::to_string(pid)), open.front()->view->textureBytes()); // one for all

    // Idle, with the keyboard in none and then in one of them.
    const auto idle = [&](const char* what) {
      const auto span = std::chrono::milliseconds(full ? 10000 : 1500);
      const double start = processorTime();
      const double engine = processorTime(pid);
      const auto end = Clock::now() + span;
      std::size_t turns = 0;
      while (Clock::now() < end) {
        // As the app does: asleep until a timer or a source is due.
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        const int timer = TimerManager::instance().pollTimeoutMs();
        const auto wait = timer < 0 ? left : std::min<std::int64_t>(left, timer);
        std::this_thread::sleep_for(std::chrono::milliseconds(std::max<std::int64_t>(1, wait)));
        Rig::pump();
        ++turns;
      }
      const double used = processorTime() - start;
      std::println(
          "{:<28} {:.1f} ms here, {:.1f} ms in the engine, {} wakes in {} ms", what, used * 1000,
          (processorTime(pid) - engine) * 1000, turns, span.count()
      );
      return turns;
    };
    TEST_CHECK(idle("idle") <= 3);
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(open.front()->node.get());
    dispatcher.setFocus(&open.front()->view->inputArea());
    open.front()->draw();
    (void)idle("idle with a caret");

    // Typing at five keys a second.
    const auto disk = [&] {
      return numberIn("/proc/self/io", "write_bytes") + numberIn(std::format("/proc/{}/io", pid), "write_bytes");
    };
    const auto wrote = disk();
    const auto until = Clock::now() + std::chrono::milliseconds(full ? 61000 : 1000);
    std::size_t keys = 0;
    while (Clock::now() < until) {
      open.front()->type(static_cast<char>('a' + (keys++ % 26)));
      open.front()->draw();
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    settleMemory();
    std::println(
        "typing {} keys: {} kB to recovery copies, {} kB written to disks in all", keys,
        open.front()->session.copiedBytes() / 1024, (disk() - wrote) / 1024
    );
    // One copy each five seconds of typing, and one more.
    TEST_CHECK(open.front()->session.copiedBytes() <= (full ? 14 : 2) * (kSize + 1000));

    dispatcher.setSceneRoot(nullptr);
    open.clear();
    Rig::until([&] { return ::kill(pid, 0) != 0; }); // the engine ends with its last text
    settleMemory();
    const auto after = memory();
    show("all closed", after, 0, 0);
    TEST_CHECK(TimerManager::instance().pollTimeoutMs() == -1);
    if (::test::budgetEnforced()) {
      // Not the text: five megabytes are open. The heap grows and shrinks in steps of about one.
      TEST_CHECK(one < before + 4500 && five < one + 5000 && after < closedOnce + 2500);
    }
  }

  // Finding in a text of a megabyte: how long the matches take to be shown, and what the open bar holds.
  void findsCheaply(::test::SceneCapture& capture) {
    Editor editor(capture, source(1'000'000));
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(editor.node.get());
    editor.view->hooks.focusWanted = [&](InputArea& area) { dispatcher.setFocus(&area); };
    dispatcher.setFocus(&editor.view->inputArea());
    const auto find = [&] {
      TEST_CHECK(editor.view->key({.sym = 'f', .utf32 = 0, .modifiers = KeyMod::Ctrl, .pressed = true}));
      const auto start = Clock::now();
      for (const char c : std::string_view("value")) {
        editor.type(c);
      }
      Rig::until([&] { return editor.view->findBar()->outcome().starts_with("1 of 10000"); });
      editor.draw();
      return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    const auto close = [&] {
      TEST_CHECK(editor.view->key({.sym = XKB_KEY_Escape, .utf32 = 0, .modifiers = 0, .pressed = true}));
      editor.draw();
      settleMemory();
    };
    (void)find(); // the letters and icons of the bar are loaded once
    close();
    const auto before = memory();
    const auto time = find();
    settleMemory();
    const auto open = memory();
    dispatcher.setFocus(nullptr);
    TEST_CHECK(TimerManager::instance().pollTimeoutMs() == -1); // without the keyboard the bar runs nothing
    dispatcher.setFocus(&editor.view->findBar()->queryArea());
    close();
    std::println(
        "find 10000 matches in 1 MB    {:.1f} ms for five letters, {} kB more with the bar open, {} kB once closed",
        time, static_cast<long>(open) - static_cast<long>(before),
        static_cast<long>(memory()) - static_cast<long>(before)
    );
    if (::test::budgetEnforced()) {
      TEST_CHECK(open < before + 2500 && time < 1000);
    }
    dispatcher.setSceneRoot(nullptr);
  }

  // The middle one of the times from a key to the frame that shows it.
  double keyTime(Editor& editor, int keys, char c) {
    std::vector<double> times;
    for (int i = 0; i < keys; ++i) {
      const auto start = Clock::now();
      editor.type(c);
      editor.draw();
      times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    std::ranges::nth_element(times, times.begin() + (keys / 2));
    return times[static_cast<std::size_t>(keys / 2)];
  }

  // Wrapped lines against whole ones, in a megabyte of prose: a key, a page and a width, each to the frame that shows
  // it, and a pane that gets narrower with every frame.
  void wrapsCheaply(::test::SceneCapture& capture) {
    const int steps = std::getenv("LUCIOLE_MEASURE") != nullptr ? 60 : 12;
    Editor editor(capture, prose(1'000'000), "a.txt");
    const bool wraps = editor.view->mayWrap();
    const int pid = editor.engine->pid();
    struct Cost {
      double middle = 0; // milliseconds
      double here = 0;   // of the processor for each step
      double engine = 0;
    };
    const auto measure = [&](const std::function<void(int step)>& act, bool waits = true) {
      std::vector<double> times;
      const auto here = processorTime();
      const auto there = processorTime(pid);
      for (int i = 0; i < steps; ++i) {
        const auto start = Clock::now();
        act(i);
        waits ? editor.draw() : editor.frame();
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
      }
      editor.draw();
      std::ranges::nth_element(times, times.begin() + (steps / 2));
      return Cost{
          .middle = times[static_cast<std::size_t>(steps / 2)],
          .here = (processorTime() - here) * 1000 / steps,
          .engine = (processorTime(pid) - there) * 1000 / steps,
      };
    };
    const auto press = [&](std::uint32_t sym) {
      TEST_CHECK(editor.view->key({.sym = sym, .utf32 = 0, .modifiers = 0, .pressed = true}));
    };
    std::vector<std::vector<Cost>> costs;
    std::vector<std::pair<std::size_t, std::size_t>> held;
    for (const bool wrapped : wraps ? std::vector{false, true} : std::vector{false}) {
      editor.view->setWrapped(wrapped);
      editor.width = 1000;
      editor.view->goTo(500'000);
      editor.draw();
      auto& of = costs.emplace_back();
      of.push_back(measure([&](int step) { editor.type(step % 6 == 5 ? ' ' : 'x'); }));
      of.push_back(measure([&](int step) { press(step < steps / 2 ? XKB_KEY_Page_Down : XKB_KEY_Page_Up); }));
      of.push_back(measure([&](int step) { editor.width = 1000 - (step * 600 / steps); }));
      of.push_back(measure([&](int step) { editor.width = 400 + (step * 600 / steps); }, false));
      settleMemory();
      held.emplace_back(memory(), memory(std::to_string(pid)));
      for (std::size_t i = 0; i < of.size(); ++i) {
        constexpr std::array<std::string_view, 4> kNames{"a key", "a page", "a width", "a width in each frame"};
        std::println(
            "{:<22} {}: {:6.2f} ms to its frame, processor {:.2f} ms here and {:.2f} in the engine", kNames.at(i),
            wrapped ? "wrapped" : "whole  ", of[i].middle, of[i].here, of[i].engine
        );
      }
      std::println("{} kB here, {} kB in the engine", held.back().first, held.back().second);
    }
    waitUntilNothingDue(editor);
    if (::test::budgetEnforced() && wraps) {
      for (std::size_t i = 0; i < 2; ++i) {
        TEST_CHECK(costs[1][i].middle < costs[0][i].middle + 5);
      }
      TEST_CHECK(costs[1][2].middle < costs[0][2].middle + 30 && costs[1][3].middle < costs[0][3].middle + 5);
      TEST_CHECK(held[1].first < held[0].first + 1000 && held[1].second < held[0].second + 2000);
    }
  }

  // What an application adds: a mark on every line of a megabyte and an element under every hundredth.
  void extendsCheaply(::test::SceneCapture& capture) {
    Editor editor(capture, source(1'000'000));
    const auto pid = std::to_string(editor.engine->pid());
    const auto lines = editor.view->lineCount() - 1;
    (void)keyTime(editor, 21, 'x');
    settleMemory();
    const auto before = memory();
    const auto engine = memory(pid);
    const auto plain = keyTime(editor, 41, 'x');
    const auto extension = editor.view->extend({});
    std::vector<EditorLineMark> marks;
    marks.reserve(lines);
    for (std::uint32_t line = 0; line < lines; ++line) {
      marks.push_back({.first = line, .count = 1, .kind = EditorMarkKind::Changed});
    }
    const auto start = Clock::now();
    TEST_CHECK(editor.view->setLineMarks(extension, editor.session.text().revision(), std::move(marks)));
    Rig::until([&] { return !editor.session.text().rows().marks.empty(); });
    const auto placed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    editor.draw();
    const auto marked = keyTime(editor, 41, 'x');
    for (std::uint32_t line = 50; line < lines; line += 100) {
      TEST_CHECK(
          editor.view->addElement(extension, {.line = line, .height = 20, .node = std::make_unique<Node>()}) != 0
      );
    }
    editor.draw();
    const auto typed = keyTime(editor, 41, 'x');
    const auto split = keyTime(editor, 41, '\n'); // moves every element
    settleMemory();
    const auto with = memory();
    const auto engineWith = memory(pid);
    waitUntilNothingDue(editor);
    editor.view->retract(extension);
    std::println(
        "{} marks, {} elements: placed in {:.1f} ms, {} kB more here, {} kB more in the engine", lines, lines / 100,
        placed, static_cast<long>(with) - static_cast<long>(before),
        static_cast<long>(engineWith) - static_cast<long>(engine)
    );
    std::println(
        "a key to its frame: {:.2f} ms without them, {:.2f} with the marks, {:.2f} with both, {:.2f} for a line break",
        plain, marked, typed, split
    );
    if (::test::budgetEnforced()) {
      TEST_CHECK(with < before + 6000 && marked < plain + 5 && split < plain + 20);
    }
  }

  // Folding: what can be folded in a megabyte, all of it folded, and keys with thousands of folds closed.
  void foldsCheaply(::test::SceneCapture& capture) {
    std::string text;
    for (int i = 0; text.size() < 1'000'000; ++i) {
      text += std::format("fn work_{}() {{\n    let value = compute(\"{}\"); // a remark\n    value\n}}\n\n", i, i);
    }
    Editor editor(capture, text);
    const auto pid = std::to_string(editor.engine->pid());
    (void)keyTime(editor, 21, 'x');
    settleMemory();
    const auto before = memory();
    const auto engine = memory(pid);
    const auto plain = keyTime(editor, 41, 'x');
    const auto lines = editor.view->lineCount();
    const auto start = Clock::now();
    editor.view->foldAll();
    editor.draw();
    const auto folded = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    TEST_CHECK(editor.view->lineHidden(2));
    const auto typed = keyTime(editor, 41, 'x');
    const auto split = keyTime(editor, 41, '\n'); // moves every fold
    TEST_CHECK(editor.view->lineHidden(lines - 4) || editor.view->lineHidden(lines - 5));
    // One of them opens, as a line is put between its first one and the rest.
    editor.session.goTo(static_cast<std::uint32_t>(144 + text.find('{') + 1));
    editor.draw();
    const auto opening = Clock::now();
    editor.type('\n');
    editor.draw();
    const auto opened = std::chrono::duration<double, std::milli>(Clock::now() - opening).count();
    TEST_CHECK(!editor.view->lineHidden(44));
    settleMemory();
    waitUntilNothingDue(editor);
    const auto with = memory();
    std::println(
        "fold all of {} lines: {:.1f} ms, {} kB more here, {} kB more in the engine", lines, folded,
        static_cast<long>(with) - static_cast<long>(before), static_cast<long>(memory(pid)) - static_cast<long>(engine)
    );
    std::println(
        "a key to its frame: {:.2f} ms without folds, {:.2f} with them, {:.2f} for a line break; one opened in {:.2f}",
        plain, typed, split, opened
    );
    if (::test::budgetEnforced()) {
      TEST_CHECK(
          with < before + 6000 && folded < 500 && typed < plain + 5 && split < plain + 40 && opened < plain + 80
      );
    }
  }

  // A search of a project: LUCIOLE_MEASURE_FILE names a file in one and LUCIOLE_MEASURE_NAME the name, otherwise there
  // are 1,000 files, one in ten of which holds it.
  void searchesCheaply() {
    const luciole::test::TempFolder folder("luciole-search-cost");
    const char* const given = std::getenv("LUCIOLE_MEASURE_FILE");
    const char* const name = std::getenv("LUCIOLE_MEASURE_NAME");
    std::filesystem::path edited = folder.path() / "edited.rs";
    if (given != nullptr) {
      edited = given;
    } else {
      const auto with = source(8000) + "fn wanted() {}\n";
      const auto without = source(8000);
      for (int i = 0; i < 1000; ++i) {
        std::ofstream(folder.path() / std::format("{}.rs", i)) << (i % 10 == 0 ? with : without);
      }
    }
    settleMemory();
    const auto before = memory();
    std::size_t files = 0;
    std::size_t places = 0;
    std::size_t engine = 0;
    std::size_t most = 0;
    std::optional<ProjectUses::End> end;
    const auto start = Clock::now();
    std::optional<double> first;
    ProjectUses search(
        program().value(), name != nullptr ? name : "wanted", edited,
        [&](const auto& found) {
          first = first.value_or(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
          ++files;
          places += found.places.size();
          engine = std::max(engine, numberIn(std::format("/proc/{}/status", search.pid()), "VmHWM"));
          most = std::max(most, memory());
        },
        [&](const auto& ended) { end = ended; }
    );
    Rig::until([&] { return end.has_value(); });
    const auto time = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    settleMemory();
    std::println(
        "search {} files: {} uses in {}, the first after {:.0f} ms, all after {:.0f} ms; {} kB more here at most, {} "
        "kB "
        "after; {} kB in the engine at most",
        end->files, places, files, first.value_or(0), time, static_cast<long>(most) - static_cast<long>(before),
        static_cast<long>(memory()) - static_cast<long>(before), engine
    );
    TEST_CHECK(end->failure.empty() && (given != nullptr || (files == 100 && places == 100)));
    if (::test::budgetEnforced() && given == nullptr) {
      TEST_CHECK(most < before + 6000 && engine < 12000);
    }
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  const luciole::test::TempFolder state("luciole-engine-cost");
  g_setenv("XDG_STATE_HOME", state.path().c_str(), TRUE);
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  costsLittle(*capture);
  findsCheaply(*capture);
  extendsCheaply(*capture);
  foldsCheaply(*capture);
  wrapsCheaply(*capture);
  searchesCheaply();
  return 0;
}
