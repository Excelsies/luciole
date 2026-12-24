#pragma once

#include "engine_editor_rig.h"
#include "ui/controls/diff_view.h"

#include <format>

// A view of changes as the root of a scene drawn offscreen, over two texts in the real engine.
namespace luciole::test::diff {
  using editing::DiffRowKind;
  using editing::DiffSide;
  using editor::MemoryClipboard;
  using engine::pixelsOf;
  using engine::program;
  using tiles::bytesOf;
  using tiles::keep;
  using tiles::Pixel;
  using Pump = engine::Rig;

  inline std::string numbered(std::size_t first, std::size_t last) {
    std::string out;
    for (auto i = first; i < last; ++i) {
      out += std::format("line {}\n", i);
    }
    return out;
  }

  struct Rig {
    ::test::SceneCapture& capture;
    MemoryClipboard clipboard;
    std::shared_ptr<incant::Engine> engine;
    std::unique_ptr<incant::Document> older;
    std::unique_ptr<incant::Document> newer;
    std::unique_ptr<DiffView> view;
    InputDispatcher dispatcher;
    int width = 700;
    int height = 400;
    float scale = 1;
    std::uint32_t held = 0; // modifiers the view reads for the pointer
    std::uint32_t serial = 0;
    std::uint32_t time = 0;
    std::size_t escapes = 0;
    std::size_t comparisons = 0;
    std::size_t framesAsked = 0;
    std::vector<std::optional<std::size_t>> inView;

    Rig(::test::SceneCapture& rig, std::string before, std::string after, std::string_view name = "notes.txt")
        : capture(rig), engine(incant::Engine::shared(program().value()).value()), older(open(std::move(before), name)),
          newer(open(std::move(after), name)) {
      view = std::make_unique<DiffView>(*older, *newer, clipboard);
      view->hooks = {
          .frameNeeded = [this] { ++framesAsked; },
          .modifiers = [this] { return held; },
          .escape = [this] { ++escapes; },
          .compared = [this] { ++comparisons; },
          .changeInView = [this](std::optional<std::size_t> change) { inView.push_back(change); },
      };
      dispatcher.setSceneRoot(view.get());
    }
    ~Rig() { dispatcher.setSceneRoot(nullptr); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    std::unique_ptr<incant::Document> open(std::string text, std::string_view name) const {
      auto document = std::make_unique<incant::Document>(engine);
      document->send(incant::request::open(name, std::move(text)), [](const incant::Reply& reply) {
        TEST_CHECK(std::holds_alternative<incant::Opened>(reply));
      });
      return document;
    }

    ::test::GlPixels frame() {
      Pump::pump();
      view->update();
      return capture.capture(*view, width, height, scale);
    }

    // Frames until all in view is drawn as the engine has it.
    ::test::GlPixels settle(std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
      auto pixels = frame();
      while (!view->settled()) {
        check(std::chrono::steady_clock::now() < deadline, "the view settled", caller);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        pixels = frame();
      }
      return pixels;
    }

    bool key(std::uint32_t sym, std::uint32_t modifiers = 0) {
      return view->key({.sym = sym, .utf32 = 0, .modifiers = modifiers, .pressed = true});
    }

    void press(float x, float y) {
      dispatcher.pointerMotion(x, y, ++serial);
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, true, ++serial, time += 10, false);
    }
    void move(float x, float y) { dispatcher.pointerMotion(x, y, ++serial); }
    void release(float x, float y) {
      (void)dispatcher.pointerButton(x, y, BTN_LEFT, false, ++serial, time += 10, false);
    }
    void click(float x, float y) {
      press(x, y);
      release(x, y);
    }
    bool wheel(float x, float y, bool vertical, int notches) {
      dispatcher.pointerEnter(x, y, ++serial);
      return dispatcher.pointerAxis(x, y, vertical ? 0 : 1, 0, 10.0 * notches, notches, 120 * notches, 0);
    }

    LayoutRect cell(DiffSide side, std::uint32_t line, std::uint32_t byte) const {
      const auto at = view->cellRect(side, line, byte);
      TEST_CHECK(at.has_value());
      return *at;
    }
    // A little left of a character's middle, so that a press puts an end of the selection before it.
    std::pair<float, float> placeOf(DiffSide side, std::uint32_t line, std::uint32_t byte) const {
      const auto at = cell(side, line, byte);
      return {at.x + (at.width * 0.3F), at.y + (at.height / 2)};
    }
    void dragFrom(std::pair<float, float> from, std::pair<float, float> to) {
      press(from.first, from.second);
      move(to.first, to.second);
      release(to.first, to.second);
    }

    // What Ctrl+C puts on the clipboard; none when it puts nothing there.
    std::optional<std::string> copied() {
      clipboard.text.reset();
      TEST_CHECK(key(XKB_KEY_c, KeyMod::Ctrl));
      // An answer to a later request says that the copy would have come by now.
      bool passed = false;
      newer->send(incant::request::hello(), [&](const incant::Reply&) { passed = true; });
      Pump::until([&] { return passed; });
      passed = false;
      newer->send(incant::request::hello(), [&](const incant::Reply&) { passed = true; });
      Pump::until([&] { return passed; });
      return clipboard.text;
    }

    // Every row in short: "=older,newer" for an unchanged line, "-older", "+newer", "older|newer" side by side with a
    // dot for a blank, and "~hidden".
    std::string rows() const {
      std::string out;
      const auto name = [](std::optional<std::uint32_t> line) { return line ? std::format("{}", *line) : "."; };
      for (std::uint32_t i = 0; i < view->rowLayout().rows(); ++i) {
        const auto row = view->rowLayout().row(i);
        out += out.empty() ? "" : " ";
        switch (row.kind) {
        case DiffRowKind::Same:
          out += std::format("={},{}", name(row.older), name(row.newer));
          break;
        case DiffRowKind::Removed:
          out += "-" + name(row.older);
          break;
        case DiffRowKind::Added:
          out += "+" + name(row.newer);
          break;
        case DiffRowKind::Paired:
          out += name(row.older) + "|" + name(row.newer);
          break;
        case DiffRowKind::Fold:
          out += std::format("~{}", row.hidden);
          break;
        }
      }
      return out;
    }
    std::uint32_t foldRow() const {
      for (std::uint32_t i = 0; i < view->rowLayout().rows(); ++i) {
        if (view->rowLayout().row(i).kind == DiffRowKind::Fold) {
          return i;
        }
      }
      TEST_CHECK(false);
      return 0;
    }
  };
} // namespace luciole::test::diff
