#pragma once

#include "code_editor_rig.h"
#include "core/deferred_call.h"
#include "incant/edited_text.h"
#include "incant/engine_path.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/place_list.h"

#include <algorithm>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <print>
#include <source_location>
#include <utility>

// An engine editor as the root of a scene drawn offscreen, over a text in the real engine.
namespace luciole::test::engine {
  namespace request = incant::request;
  using editor::MemoryClipboard;
  using incant::Selection;
  using tiles::keep;
  using tiles::Pixel;

  // The engine program these tests run, or none with the reason printed.
  inline std::optional<std::filesystem::path> program() {
    auto found = incant::findEngine(incant::EnginePlaces::fromProcess());
    if (!found) {
      std::println("skipped, as there is no text engine: {}", found.error());
      return std::nullopt;
    }
    return *found;
  }

  inline Selection caret(std::uint32_t at) { return {.anchor = at, .head = at}; }

  // Whether this run is the one that breaks lines in every editor, with a program that tests them whole otherwise.
  inline bool wrapsAll() { return std::getenv("LUCIOLE_TEST_WRAPPED") != nullptr; }

  struct Rig {
    ::test::SceneCapture& capture;
    MemoryClipboard clipboard;
    std::unique_ptr<incant::EditedText> text;
    std::unique_ptr<EngineEditorView> view;
    InputDispatcher dispatcher;
    int width = 400;
    int height = 300;
    float scale = 1;
    std::uint32_t held = 0; // modifiers the view reads for the pointer
    std::uint32_t serial = 0;
    std::uint32_t time = 0;
    std::size_t saves = 0;
    std::size_t escapes = 0;
    std::size_t framesAsked = 0;
    std::vector<std::string> refusals;

    Rig(::test::SceneCapture& rig, std::string_view content, std::string_view name = "notes.txt") : capture(rig) {
      auto running = incant::Engine::shared(program().value());
      TEST_CHECK(running.has_value());
      text = std::make_unique<incant::EditedText>(*running);
      text->onRefused = [this](const std::string& reason) { refusals.push_back(reason); };
      bool opened = false;
      text->open(name, std::string(content), [&](const std::optional<std::string>& refusal) { opened = !refusal; });
      until([&] { return opened; });
      makeView();
    }
    ~Rig() { dispatcher.setSceneRoot(nullptr); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    void makeView() {
      view = std::make_unique<EngineEditorView>(*text, clipboard);
      view->hooks.saveRequested = [this] { ++saves; };
      view->hooks.escape = [this] { ++escapes; };
      view->hooks.frameNeeded = [this] { ++framesAsked; };
      view->hooks.modifiers = [this] { return held; };
      view->setWrapped(wrapsAll());
      dispatcher.setSceneRoot(view.get());
    }

    static void pump() {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TimerManager::instance().tick();
      for (auto& call : DeferredCall::takePending()) {
        call();
      }
    }

    static void
    until(const std::function<bool()>& done, std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
      while (!done() && std::chrono::steady_clock::now() < deadline) {
        pump();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      check(done(), "the wait finished", caller);
    }

    ::test::GlPixels frame() {
      pump();
      view->update();
      return capture.capture(*view, width, height, scale);
    }

    // Frames until what the engine has is drawn, with every color known.
    ::test::GlPixels settle(std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
      const auto known = [&] {
        return view->settled() && std::ranges::all_of(text->rows().rows, &incant::Row::colored);
      };
      auto pixels = frame();
      while (!known()) {
        check(std::chrono::steady_clock::now() < deadline, "the view settled", caller);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        pixels = frame();
      }
      return pixels;
    }

    // The height of a pane that holds so many rows of the font in use.
    int heightOf(float rows) {
      settle();
      const auto cell = view->cellRect(0, 0);
      TEST_CHECK(cell.has_value());
      return static_cast<int>(std::lround(rows * cell->height));
    }

    void focus() { dispatcher.setFocus(&view->inputArea()); }

    void key(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
      dispatcher.keyEvent(sym, utf32, modifiers, true);
      dispatcher.keyEvent(sym, utf32, modifiers, false);
    }

    void type(std::string_view ascii) {
      for (const char c : ascii) {
        const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
        key(code, 0, code);
      }
    }

    bool offer(std::uint32_t sym, std::uint32_t modifiers = 0, std::uint32_t utf32 = 0) {
      return view->key({.sym = sym, .utf32 = utf32, .modifiers = modifiers, .pressed = true});
    }

    void press(float x, float y) {
      dispatcher.pointerMotion(x, y, ++serial);
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, time += 10, false);
    }
    void release(float x, float y) {
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, time += 10, false);
    }
    void click(float x, float y) {
      press(x, y);
      release(x, y);
    }
    // The middle of a character, a little left of it so that a click puts the caret before it.
    std::pair<float, float> placeOf(std::uint32_t line, std::uint32_t byte) {
      settle();
      const auto cell = view->cellRect(line, byte);
      TEST_CHECK(cell.has_value());
      return {cell->x + (cell->width * 0.3F), cell->y + (cell->height / 2)};
    }
    void clickAt(std::uint32_t line, std::uint32_t byte) {
      const auto [x, y] = placeOf(line, byte);
      click(x, y);
    }

    bool wheel(float x, float y, bool vertical, int notches) {
      dispatcher.pointerEnter(x, y, ++serial);
      return dispatcher.pointerAxis(x, y, vertical ? 0 : 1, 0, 10.0 * notches, notches, 120 * notches, 0);
    }

    const std::vector<Selection>& selections() {
      settle();
      return text->rows().selections;
    }
    void select(const std::vector<Selection>& wanted) {
      text->move(request::select(wanted));
      settle();
    }

    // The file's bytes as a save would write them, once every key is done.
    std::string content() {
      if (view != nullptr && !text->closed()) {
        until([&] { return view->line().idle(); });
      }
      std::optional<std::string> bytes;
      text->content([&](auto given) {
        TEST_CHECK(given.has_value());
        bytes = std::move(*given);
      });
      until([&] { return bytes.has_value(); });
      return *bytes;
    }
  };

  // Pixels near `color` in the rectangle.
  inline std::size_t
  pixelsOf(const ::test::GlPixels& pixels, const LayoutRect& at, float scale, const Pixel& color, int near = 40) {
    std::size_t count = 0;
    const auto edge = [&](float value) { return static_cast<int>(std::lround(value * scale)); };
    for (int y = std::max(0, edge(at.y)); y < std::min(pixels.height, edge(at.y + at.height)); ++y) {
      for (int x = std::max(0, edge(at.x)); x < std::min(pixels.width, edge(at.x + at.width)); ++x) {
        count += tiles::distance(pixels.at(x, y), color) <= near ? 1 : 0;
      }
    }
    return count;
  }

  // The answer to the edit on its way leaves the picture as `before` while it is not known where the lines are.
  inline void keepsPicture(Rig& rig, const ::test::GlPixels& before) {
    // Right with the edit's answer, before anything asked because of it can be answered.
    bool heard = false;
    rig.text->onModified = [&] {
      if (std::exchange(heard, rig.text->settled()) || !rig.text->settled()) {
        return;
      }
      TEST_CHECK(!rig.view->settled());
      rig.view->update();
      TEST_CHECK(rig.capture.capture(*rig.view, rig.width, rig.height, rig.scale).rgba == before.rgba);
    };
    Rig::until([&] { return heard; });
    rig.text->onModified = nullptr;
  }
} // namespace luciole::test::engine
