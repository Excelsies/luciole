#pragma once

#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "render/scene/input_dispatcher.h"
#include "scene_capture.h"
#include "test_check.h"
#include "thumbnails/pdf_pages.h"
#include "ui/workbench/pdf_pages_view.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <memory>
#include <string>
#include <thread>

// The PDF page stack drawn offscreen over a real document: the view, a dispatcher and a capture, frame by frame.
namespace luciole::test::pdfview {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;

  constexpr int kWidth = 400;
  constexpr int kHeight = 500;

  struct Rig {
    ::test::SceneCapture& capture;
    luciole::PdfSource source;
    luciole::PdfInfo info;
    std::unique_ptr<luciole::PdfPagesView> view;
    InputDispatcher dispatcher;
    int width = kWidth;
    int height = kHeight;
    float scale = 1;
    std::size_t framesAsked = 0;
    std::uint32_t serial = 0;

    Rig(::test::SceneCapture& rig, const fs::path& file, const std::string& bytes) : capture(rig) {
      std::ofstream(file, std::ios::binary) << bytes;
      source = {.path = file.string(), .size = fs::file_size(file), .modified = std::nullopt};
      auto read = luciole::readPdfInfo(source, luciole::CancelToken{});
      TEST_CHECK(read.has_value());
      info = std::move(*read);
      view = std::make_unique<luciole::PdfPagesView>(source);
      view->onFrameNeeded = [this] { ++framesAsked; };
      view->setTextSize(12);
      view->setDocument(
          info, {{"Pages", std::to_string(info.pages)}, {"Page size", info.pageSize}, {"Location", "/x"}}
      );
      dispatcher.setSceneRoot(view.get());
    }

    ::test::GlPixels frame() {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TimerManager::instance().tick();
      view->update();
      return capture.capture(*view, width, height, scale);
    }

    // Frames until `done` holds; fails after ten seconds.
    template <typename Done>::test::GlPixels until(Done&& done) {
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      for (;;) {
        auto pixels = frame();
        if (done()) {
          return pixels;
        }
        TEST_CHECK(Clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }

    // Frames until the pages in view have their pictures and nothing is rendering or waiting.
    ::test::GlPixels settle() {
      return until([&] {
        if (view->holding() || view->rendering() > 0) {
          return false;
        }
        const auto window = view->layout().visible(view->scrollY(), view->scrollY() + static_cast<float>(height));
        for (auto page = window.first; page < window.last; ++page) {
          if (!view->failure(page) && !std::ranges::contains(view->residentPages(), page)) {
            return false;
          }
        }
        return true;
      });
    }

    bool wheel(float x, float y, bool vertical, int notches) {
      dispatcher.pointerEnter(x, y, ++serial);
      return dispatcher.pointerAxis(x, y, vertical ? 0 : 1, 0, 10.0 * notches, notches, 120 * notches, 0);
    }

    // The pixel at the middle of the part of page `page` that is in view.
    std::array<std::uint8_t, 4> middleOf(const ::test::GlPixels& pixels, std::size_t page) {
      const float left = view->layout().pageLeft() - view->scrollX();
      const float top = view->layout().pageTop(page) - view->scrollY();
      const float x0 = std::max(left, 0.0F);
      const float x1 = std::min(left + view->layout().pageWidth(), static_cast<float>(width));
      const float y0 = std::max(top, 0.0F);
      const float y1 = std::min(top + view->layout().pageHeight(page), static_cast<float>(height));
      TEST_CHECK(x1 > x0 && y1 > y0);
      return pixels.at(static_cast<int>((x0 + x1) / 2 * scale), static_cast<int>((y0 + y1) / 2 * scale));
    }
  };

} // namespace luciole::test::pdfview
