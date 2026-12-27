#pragma once

#include "engine_editor_rig.h"
#include "ui/controls/label.h"
#include "ui/controls/markdown_view.h"

#include <format>
#include <string>
#include <vector>

namespace luciole::test::engine {
  // The view as the root of a scene, over a text in the real engine.
  struct Shown {
    Rig rig; // its editor stays as it was made
    std::unique_ptr<MarkdownView> view;
    int width = 420;
    int height = 700;
    float scale = 1;
    std::size_t frames = 0;
    std::size_t saves = 0;
    std::size_t closes = 0;
    std::vector<std::string> links;

    Shown(::test::SceneCapture& capture, std::string_view text, std::uint32_t line = 0, std::string_view name = "a.md")
        : rig(capture, text, name) {
      rig.settle();
      make(line);
    }
    ~Shown() { rig.dispatcher.setSceneRoot(nullptr); }
    Shown(const Shown&) = delete;
    Shown& operator=(const Shown&) = delete;

    void make(std::uint32_t line) {
      view = std::make_unique<MarkdownView>(*rig.text, line);
      view->hooks = {
          .frameNeeded = [this] { ++frames; },
          .saveRequested = [this] { ++saves; },
          .closed = [this] { ++closes; },
          .linkOpened = [this](const std::string& address) { links.push_back(address); },
      };
      rig.dispatcher.setSceneRoot(view.get());
    }

    ::test::GlPixels frame() {
      Rig::pump();
      view->update();
      return rig.capture.capture(*view, width, height, scale);
    }
    ::test::GlPixels settle(std::source_location caller = std::source_location::current()) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
      auto pixels = frame();
      while (!view->settled()) {
        luciole::test::check(std::chrono::steady_clock::now() < deadline, "the view settled", caller);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        pixels = frame();
      }
      return pixels;
    }
    bool offer(std::uint32_t sym, std::uint32_t modifiers = 0) const {
      return view->key({.sym = sym, .utf32 = 0, .modifiers = modifiers, .pressed = true});
    }
    LayoutRect at(std::uint32_t line, std::source_location caller = std::source_location::current()) const {
      const auto found = view->lineRect(line);
      luciole::test::check(found.has_value(), std::format("line {} is in view", line).c_str(), caller);
      return *found;
    }
    // A place on the link with this address, or none.
    std::optional<std::pair<float, float>> placeOf(std::string_view address) const {
      for (float y = 1; y < static_cast<float>(height); y += 3) {
        for (float x = 1; x < static_cast<float>(width); x += 3) {
          if (view->linkAt(x, y) == address) {
            return std::pair{x, y};
          }
        }
      }
      return std::nullopt;
    }
  };
} // namespace luciole::test::engine
