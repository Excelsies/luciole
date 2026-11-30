#include "core/timer_manager.h"
#include "fs/cancel_token.h"
#include "pdf_fixture.h"
#include "png_writer.h"
#include "scene_capture.h"
#include "temp_folder.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/pdf_pages.h"
#include "thumbnails/thumbnail_codec.h"
#include "ui/workbench/pdf_page_feed.h"
#include "ui/workbench/pdf_pages_view.h"
#include "ui/workbench/pdf_tiles.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <glib.h>
#include <memory>
#include <print>
#include <string>
#include <thread>
#include <vector>

// Pages shown larger than a whole-page render stay sharp: the part in view is drawn from tiles rendered at the pixels
// it occupies, over the whole page picture, which stays the placeholder. Real documents, the real provider process, and
// the pixels of what is drawn compared with pdftoppm run directly for the same region.
namespace {
  namespace fs = std::filesystem;
  using luciole::PdfPagesView;
  using luciole::test::tiles::bytesOf;
  using luciole::test::tiles::distance;
  using Clock = std::chrono::steady_clock;

  constexpr float kSide = 12; // the pages' side margin
  constexpr int kHeight = 500;

  // A region of pixels, row by row, three bytes a pixel.
  struct Pixels {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;
    int at(int x, int y, int channel) const {
      return rgb
          [((static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) + static_cast<std::size_t>(x)) * 3
           + static_cast<std::size_t>(channel)];
    }
  };

  Pixels fromImage(const LoadedImageFile& image) {
    Pixels out{.width = image.width, .height = image.height, .rgb = {}};
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
      out.rgb.insert(out.rgb.end(), {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]});
    }
    return out;
  }

  // The reference: pdftoppm run directly for page 1 at `side`, cut to [x, x + width) by [y, y + height).
  Pixels reference(const fs::path& pdf, const fs::path& scratch, int side, int x, int y, int width, int height) {
    const auto out = scratch / "reference";
    const std::vector<std::string> command{"pdftoppm",   "-singlefile",
                                           "-scale-to",  std::to_string(side),
                                           "-x",         std::to_string(x),
                                           "-y",         std::to_string(y),
                                           "-W",         std::to_string(width),
                                           "-H",         std::to_string(height),
                                           "-png",       "-q",
                                           pdf.string(), out.string()};
    std::vector<char*> argv;
    for (const auto& word : command) {
      argv.push_back(const_cast<char*>(word.c_str()));
    }
    argv.push_back(nullptr);
    gint status = -1;
    TEST_CHECK(g_spawn_sync(
        nullptr, argv.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &status, nullptr
    ));
    TEST_CHECK(status == 0);
    std::ifstream file(out.string() + ".png", std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto decoded = luciole::readThumbnailPng(
        bytes, luciole::kMaxPdfPageSide, {.maxSide = luciole::kMaxPdfPageSide, .maxBytes = 64U * 1024U * 1024U}
    );
    if (!decoded) {
      std::println(stderr, "reference PNG: {} ({} bytes)", decoded.error(), bytes.size());
    }
    TEST_CHECK(decoded.has_value());
    return fromImage(decoded->image);
  }

  // What a view without tiles draws: the page rendered at the cap, stretched to `side` pixels, bilinear as the GPU
  // does, cut to the same region.
  Pixels stretched(const fs::path& pdf, int side, int x, int y, int width, int height) {
    const luciole::PdfSource source{.path = pdf.string(), .size = fs::file_size(pdf), .modified = std::nullopt};
    const auto whole = luciole::renderPdfPage(source, 1, luciole::kMaxPdfPageSide, luciole::CancelToken{});
    TEST_CHECK(whole.has_value());
    const auto small = fromImage(*whole);
    const double scale = static_cast<double>(small.height) / static_cast<double>(side); // portrait page
    Pixels out{.width = width, .height = height, .rgb = {}};
    for (int row = 0; row < height; ++row) {
      for (int column = 0; column < width; ++column) {
        const double sx = std::clamp(((x + column + 0.5) * scale) - 0.5, 0.0, small.width - 1.0);
        const double sy = std::clamp(((y + row + 0.5) * scale) - 0.5, 0.0, small.height - 1.0);
        const int x0 = static_cast<int>(sx);
        const int y0 = static_cast<int>(sy);
        const int x1 = std::min(x0 + 1, small.width - 1);
        const int y1 = std::min(y0 + 1, small.height - 1);
        const double fx = sx - x0;
        const double fy = sy - y0;
        for (int channel = 0; channel < 3; ++channel) {
          const double top = (small.at(x0, y0, channel) * (1 - fx)) + (small.at(x1, y0, channel) * fx);
          const double bottom = (small.at(x0, y1, channel) * (1 - fx)) + (small.at(x1, y1, channel) * fx);
          out.rgb.push_back(static_cast<std::uint8_t>(std::lround((top * (1 - fy)) + (bottom * fy))));
        }
      }
    }
    return out;
  }

  struct Rig {
    ::test::SceneCapture& capture;
    fs::path file;
    luciole::PdfSource source;
    luciole::PdfInfo info;
    std::unique_ptr<PdfPagesView> view;
    int width;
    float scale;
    int height = kHeight;

    Rig(::test::SceneCapture& rig, const fs::path& path, const std::string& bytes, int paneWidth, float outputScale)
        : capture(rig), file(path), width(paneWidth), scale(outputScale) {
      std::ofstream(path, std::ios::binary) << bytes;
      source = {.path = path.string(), .size = fs::file_size(path), .modified = std::nullopt};
      auto read = luciole::readPdfInfo(source, luciole::CancelToken{});
      TEST_CHECK(read.has_value());
      info = std::move(*read);
      view = std::make_unique<PdfPagesView>(source);
      view->setTextSize(12);
      view->setDocument(info, {{"Pages", std::to_string(info.pages)}});
    }

    ::test::GlPixels frame() {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TimerManager::instance().tick();
      view->update();
      return capture.capture(*view, width, height, scale);
    }

    template <typename Done>::test::GlPixels until(Done&& done) {
      const auto deadline = Clock::now() + std::chrono::seconds(30);
      for (;;) {
        auto pixels = frame();
        if (done()) {
          return pixels;
        }
        if (Clock::now() >= deadline) {
          std::println(
              stderr, "no settle: holding {} rendering {} tiles {} pages {} failed tiles {} scrollY {} of {}",
              view->holding(), view->rendering(), view->residentTiles(), view->residentPages().size(),
              view->failedTiles(), view->scrollY(), view->maxScrollY()
          );
        }
        TEST_CHECK(Clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }

    // Frames until the page in view has its picture and every tile the view wants, and nothing runs.
    ::test::GlPixels settle(std::size_t page = 0, bool tiles = true) {
      return until([&] {
        return !view->holding()
            && view->rendering() == 0
            && std::ranges::contains(view->residentPages(), page)
            && (!tiles || view->residentTiles() > 0);
      });
    }

    // The page's origin in device pixels, as drawn.
    std::pair<int, int> origin(std::size_t page) const {
      const float left = view->layout().pageLeft() - view->scrollX();
      const float top = view->layout().pageTop(page) - view->scrollY();
      return {static_cast<int>(std::lround(left * scale)), static_cast<int>(std::lround(top * scale))};
    }
  };

  // The mean difference between what was drawn in a region of the capture and `expected`, over the three color
  // channels.
  double
  meanDifference(const ::test::GlPixels& drawn, int originX, int originY, const Pixels& expected, int px, int py) {
    double sum = 0;
    for (int row = 0; row < expected.height; ++row) {
      for (int column = 0; column < expected.width; ++column) {
        const auto got = drawn.at(originX + px + column, originY + py + row);
        for (int channel = 0; channel < 3; ++channel) {
          sum += std::abs(static_cast<int>(got[static_cast<std::size_t>(channel)]) - expected.at(column, row, channel));
        }
      }
    }
    return sum / (3.0 * expected.width * expected.height);
  }

  // The region of the page the capture shows well inside it: clear of the page's edge, the scroll bars and the clip.
  struct Region {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  Region insideView(const Rig& rig, const std::pair<int, int>& origin) {
    const int bufferWidth = static_cast<int>(std::lround(static_cast<float>(rig.width) * rig.scale));
    const int bufferHeight = static_cast<int>(std::lround(static_cast<float>(kHeight) * rig.scale));
    const int margin = static_cast<int>(40 * rig.scale);
    const Region region{
        .x = margin - origin.first,
        .y = margin - origin.second,
        .width = bufferWidth - (2 * margin),
        .height = bufferHeight - (2 * margin)
    };
    TEST_CHECK(region.x >= 0 && region.y >= 0);
    return region;
  }

  // With LUCIOLE_CAPTURE_DIR set, keeps what was drawn and the reference beside it for viewing.
  void keep(const ::test::GlPixels& pixels, const fs::path& folder, const std::string& name) {
    const char* dir = std::getenv("LUCIOLE_CAPTURE_DIR");
    if (dir == nullptr || dir[0] == '\0') {
      return;
    }
    TEST_CHECK(::test::writePng(pixels, fs::path(dir) / std::format("pdf-tiles-{}.png", name)));
    fs::copy_file(
        folder / "reference.png", fs::path(dir) / std::format("pdf-tiles-{}-reference.png", name),
        fs::copy_options::overwrite_existing
    );
  }

  // The tiles show: after the settle the part in view is as sharp as pdftoppm's own render of it, and much sharper
  // than the whole page stretched. Checked at both output scales.
  void
  theTilesAreSharperThanTheStretchedPage(::test::SceneCapture& capture, const fs::path& folder, int pane, float scale) {
    Rig rig(capture, folder / std::format("sharp-{}.pdf", pane), luciole::test::pdf::ruled(), pane, scale);
    rig.view->setZoom(3.0F);
    const auto pixels = rig.settle();
    const float pageWidth = rig.view->layout().pageWidth();
    const float pageHeight = rig.view->layout().pageHeight(0);
    const int side = luciole::pdfTileScaleFor(pageWidth, pageHeight, scale);
    TEST_CHECK(side > luciole::kMaxPdfPageSide);
    TEST_CHECK(rig.view->tileSide(0) == side);
    const auto origin = rig.origin(0);
    const auto region = insideView(rig, origin);
    TEST_CHECK(region.width > 100 && region.height > 100);
    const auto direct = reference(rig.file, folder, side, region.x, region.y, region.width, region.height);
    keep(pixels, folder, std::format("sharp-{}", pane));
    const auto before = stretched(rig.file, side, region.x, region.y, region.width, region.height);
    const double tiled = meanDifference(pixels, origin.first, origin.second, direct, region.x, region.y);
    double blurred = 0;
    for (int i = 0; i < direct.width * direct.height * 3; ++i) {
      blurred += std::abs(direct.rgb[static_cast<std::size_t>(i)] - before.rgb[static_cast<std::size_t>(i)]);
    }
    blurred /= static_cast<double>(direct.width) * direct.height * 3;
    std::println("scale {}: tiles differ from pdftoppm by {:.2f}, the stretched page by {:.2f}", scale, tiled, blurred);
    TEST_CHECK(tiled < 1.5);
    TEST_CHECK(blurred > 4 * tiled && blurred > 5);
    TEST_CHECK(rig.view->residentTiles() > 1);
  }

  // Across a tile boundary no column or row of the drawn region departs from pdftoppm's: no gap, overlap or shift.
  void noSeamAtATileBoundary(::test::SceneCapture& capture, const fs::path& folder, int pane, float scale) {
    Rig rig(capture, folder / std::format("seam-{}.pdf", pane), luciole::test::pdf::ruled(), pane, scale);
    rig.view->setZoom(3.0F);
    const auto pixels = rig.settle();
    const int side = luciole::pdfTileScaleFor(rig.view->layout().pageWidth(), rig.view->layout().pageHeight(0), scale);
    const auto origin = rig.origin(0);
    const auto region = insideView(rig, origin);
    const auto direct = reference(rig.file, folder, side, region.x, region.y, region.width, region.height);
    std::vector<double> columns;
    std::vector<double> rows;
    for (int column = 0; column < direct.width; ++column) {
      double sum = 0;
      for (int row = 0; row < direct.height; ++row) {
        const auto got = pixels.at(origin.first + region.x + column, origin.second + region.y + row);
        sum += std::abs(static_cast<int>(got[0]) - direct.at(column, row, 0));
      }
      columns.push_back(sum / direct.height);
    }
    for (int row = 0; row < direct.height; ++row) {
      double sum = 0;
      for (int column = 0; column < direct.width; ++column) {
        const auto got = pixels.at(origin.first + region.x + column, origin.second + region.y + row);
        sum += std::abs(static_cast<int>(got[0]) - direct.at(column, row, 0));
      }
      rows.push_back(sum / direct.width);
    }
    // The pixels on each side of every tile boundary in view, and the worst of all the rows and columns.
    int boundaries = 0;
    for (const auto& [list, start] : {std::pair{&columns, region.x}, std::pair{&rows, region.y}}) {
      TEST_CHECK(*std::ranges::max_element(*list) < 3.0);
      for (std::size_t at = 0; at < list->size(); ++at) {
        const int pixel = start + static_cast<int>(at);
        if (pixel % luciole::kPdfTileSide <= 1 || pixel % luciole::kPdfTileSide >= luciole::kPdfTileSide - 1) {
          ++boundaries;
          TEST_CHECK((*list)[at] < 3.0);
        }
      }
    }
    TEST_CHECK(boundaries >= 4);
  }

  void keepWithinBounds(const Rig& rig) {
    TEST_CHECK(rig.view->residentTiles() <= luciole::kMostPdfTiles);
    TEST_CHECK(rig.view->tileBytes() <= luciole::kMostPdfTileBytes);
    TEST_CHECK(rig.view->rendering() <= luciole::PdfPageFeed::kMostRendering);
    TEST_CHECK(rig.view->residentPages().size() <= PdfPagesView::kMostTextures);
  }

  // A view with room for more tiles than the plan keeps asks for exactly the ones it keeps, once: when every one has
  // arrived nothing renders and no render starts, however long the view idles.
  void anIdleViewAsksForNothing(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "idle.pdf", luciole::test::pdf::ruled(), 3800, 1.0F);
    rig.height = 3000;
    rig.view->setZoom(3.0F);
    rig.frame();
    // The middle of the page, so every tile the plan holds is whole.
    rig.view->scrollTo(rig.view->maxScrollX() / 2, 0);
    rig.until([&] {
      return !rig.view->holding() && rig.view->rendering() == 0 && rig.view->residentTiles() >= luciole::kMostPdfTiles;
    });
    std::println(
        "idle view holds {} tiles, {} bytes, {} renders started", rig.view->residentTiles(), rig.view->tileBytes(),
        rig.view->rendersStarted()
    );
    TEST_CHECK(rig.view->residentTiles() == luciole::kMostPdfTiles);
    keepWithinBounds(rig);
    const auto started = rig.view->rendersStarted();
    for (int i = 0; i < 40; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    TEST_CHECK(rig.view->rendersStarted() == started && rig.view->rendering() == 0);
    TEST_CHECK(rig.view->residentTiles() == luciole::kMostPdfTiles);
  }

  // A long scroll at 300% keeps the tiles within their bounds, and a view that is hidden frees every one.
  void aLongScrollKeepsTheTilesBounded(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "scroll.pdf", luciole::test::pdf::ruled(8), 760, 1.0F);
    rig.view->setZoom(3.0F);
    rig.settle();
    std::size_t most = 0;
    // Bounded: 80 steps of 700 logical pixels down the eight pages, then back up by the wheel's step.
    for (int step = 0; step < 80; ++step) {
      rig.view->scrollTo(rig.view->scrollX(), rig.view->scrollY() + (step < 40 ? 700.0F : -700.0F));
      rig.frame();
      most = std::max(most, rig.view->residentTiles());
      keepWithinBounds(rig);
    }
    rig.settle();
    TEST_CHECK(most > 0 && most <= luciole::kMostPdfTiles);
    keepWithinBounds(rig);
    rig.view->setShown(false);
    rig.frame();
    TEST_CHECK(rig.view->residentTiles() == 0 && rig.view->tileBytes() == 0 && rig.view->rendering() == 0);
  }

  // A zoom step while tiles render cancels them and holds new requests; the tiles that come are at the new scale.
  void aZoomMidRenderDropsTheStaleTiles(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "stale.pdf", luciole::test::pdf::ruled(2), 760, 1.0F);
    rig.view->setZoom(3.0F);
    rig.until([&] { return !rig.view->holding() && rig.view->rendering() > 0; });
    const auto started = rig.view->rendersStarted();
    const int oldSide =
        luciole::pdfTileScaleFor(rig.view->layout().pageWidth(), rig.view->layout().pageHeight(0), 1.0F);
    rig.view->setZoom(2.5F);
    rig.frame();
    TEST_CHECK(rig.view->holding() && rig.view->rendering() == 0);
    rig.settle();
    const int newSide =
        luciole::pdfTileScaleFor(rig.view->layout().pageWidth(), rig.view->layout().pageHeight(0), 1.0F);
    TEST_CHECK(newSide > luciole::kMaxPdfPageSide && newSide < oldSide);
    TEST_CHECK(rig.view->tileSide(0) == newSide);
    TEST_CHECK(rig.view->rendersStarted() > started);
    // Back at a size a whole page serves, no tile is kept.
    rig.view->setZoom(1.0F);
    rig.settle(0, false);
    TEST_CHECK(rig.view->residentTiles() == 0 && rig.view->tileSide(0) == 0);
  }

  // A tile that cannot be rendered leaves the page picture that is there, blurry as it is, with no message; the failure
  // is logged once, and the tile is asked for again only after it has left the wanted tiles and come back.
  void aFailedTileLeavesThePlaceholder(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "fail.pdf", luciole::test::pdf::ruled(), 760, 1.0F);
    rig.settle(0, false);
    TEST_CHECK(rig.view->residentTiles() == 0);
    // The file is another one by now: the renders at 300% are refused as changed, the picture in hand stays.
    std::ofstream(rig.file, std::ios::binary | std::ios::app) << "\n% more\n";
    rig.view->setZoom(3.0F);
    rig.until([&] { return !rig.view->holding() && rig.view->rendering() == 0 && rig.view->failedTiles() > 0; });
    const auto failed = rig.view->failedTiles();
    const auto started = rig.view->rendersStarted();
    const auto pixels = rig.frame();
    TEST_CHECK(rig.view->residentTiles() == 0 && rig.view->tileSide(0) == 0);
    TEST_CHECK(std::ranges::contains(rig.view->residentPages(), std::size_t{0}));
    // The picture is on screen, not the empty box: the page's white and its black lines, as the page has them.
    const auto origin = rig.origin(0);
    const auto region = insideView(rig, origin);
    const auto expected = reference(rig.file, folder, 3125, region.x, region.y, region.width, region.height);
    const double difference = meanDifference(pixels, origin.first, origin.second, expected, region.x, region.y);
    std::println("with no tile the page picture differs from pdftoppm by {:.2f}", difference);
    TEST_CHECK(difference > 3.0 && difference < 60.0);
    const auto box = bytesOf(palette.surfaceContainerHigh);
    TEST_CHECK(distance(pixels.at(origin.first + region.x + 3, origin.second + region.y + 3), box) > 30);
    // Frames later nothing is asked again.
    for (int i = 0; i < 20; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(rig.view->rendersStarted() == started && rig.view->failedTiles() == failed);
    // Each failure was written to the log once (counted, as the log is not read back here).
    TEST_CHECK(rig.view->tileFailuresLogged() == failed);

    // Scrolled away, the failed tiles are forgotten and the tiles now in view fail in their turn; none is asked twice.
    rig.view->scrollTo(rig.view->scrollX(), rig.view->maxScrollY());
    rig.until([&] { return rig.view->rendering() == 0 && rig.view->tileFailuresLogged() > failed; });
    for (int i = 0; i < 10; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto away = rig.view->tileFailuresLogged();
    TEST_CHECK(rig.view->failedTiles() == away - failed);
    const auto startedAway = rig.view->rendersStarted();
    // Back where they were, they are asked for once more, and again not while they stay.
    rig.view->scrollTo(rig.view->scrollX(), 0);
    rig.until([&] { return rig.view->rendering() == 0 && rig.view->tileFailuresLogged() > away; });
    for (int i = 0; i < 10; ++i) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    TEST_CHECK(rig.view->tileFailuresLogged() == away + failed && rig.view->failedTiles() == failed);
    TEST_CHECK(rig.view->rendersStarted() == startedAway + failed);
  }

  // A page of 6000 by 6000 points shows its content at every size of the size control, not the empty box.
  void aHugePageShowsItsContentAtEverySize(::test::SceneCapture& capture, const fs::path& folder) {
    const auto bytes = luciole::test::pdf::document({{.width = 6000, .height = 6000, .rgb = {200, 40, 40}}});
    Rig rig(capture, folder / "huge.pdf", bytes, 760, 1.0F);
    for (const float zoom : {1.0F, 2.0F, 3.0F}) {
      rig.view->setZoom(zoom);
      const auto pixels = rig.until([&] {
        return !rig.view->holding()
            && rig.view->rendering() == 0
            && std::ranges::contains(rig.view->residentPages(), 0U);
      });
      const auto origin = rig.origin(0);
      const auto region = insideView(rig, origin);
      const auto got = pixels.at(origin.first + region.x + 20, origin.second + region.y + 20);
      std::println("zoom {}: pixel {} {} {}, tile side {}", zoom, got[0], got[1], got[2], rig.view->tileSide(0));
      TEST_CHECK(distance(got, {200, 40, 40}) < 30);
    }
  }

  // A page that takes the renderer longer than its limit at the full page cap still shows its content at 300%: its
  // picture is made at a smaller size and stretched, and the tiles come over it.
  void aBusyHugePageShowsItsContentAt300(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "busy.pdf", luciole::test::pdf::busy(6000, 240000), 760, 1.0F);
    rig.view->setZoom(3.0F);
    const auto pixels = rig.until([&] {
      return !rig.view->holding()
          && rig.view->rendering() == 0
          && std::ranges::contains(rig.view->residentPages(), 0U)
          && rig.view->residentTiles() > 0;
    });
    TEST_CHECK(!rig.view->failure(0).has_value());
    const auto origin = rig.origin(0);
    const auto region = insideView(rig, origin);
    const auto box = bytesOf(palette.surfaceContainerHigh);
    for (const auto& [x, y] : {std::pair{20, 20}, {region.width - 20, 20}, {20, region.height - 20}}) {
      TEST_CHECK(distance(pixels.at(origin.first + region.x + x, origin.second + region.y + y), box) > 30);
    }
  }

  // A page that cannot be drawn at any size says so in its box, not a silent one.
  void aPageThatNeverRendersSaysSo(::test::SceneCapture& capture, const fs::path& folder) {
    Rig rig(capture, folder / "never.pdf", luciole::test::pdf::ruled(), 760, 1.0F);
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "1", 1);
    rig.until([&] { return !rig.view->holding() && rig.view->rendering() == 0 && rig.view->failure(0).has_value(); });
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    TEST_CHECK(*rig.view->failure(0) == luciole::PdfFailure::TimedOut);
    TEST_CHECK(!std::ranges::contains(rig.view->residentPages(), 0U));
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  const luciole::test::TempFolder folder("pdf-pages-tiles");
  theTilesAreSharperThanTheStretchedPage(*capture, folder.path(), 760, 1.0F);
  theTilesAreSharperThanTheStretchedPage(*capture, folder.path(), 400, 2.0F);
  noSeamAtATileBoundary(*capture, folder.path(), 760, 1.0F);
  noSeamAtATileBoundary(*capture, folder.path(), 400, 2.0F);
  anIdleViewAsksForNothing(*capture, folder.path());
  aLongScrollKeepsTheTilesBounded(*capture, folder.path());
  aZoomMidRenderDropsTheStaleTiles(*capture, folder.path());
  aFailedTileLeavesThePlaceholder(*capture, folder.path());
  aHugePageShowsItsContentAtEverySize(*capture, folder.path());
  aBusyHugePageShowsItsContentAt300(*capture, folder.path());
  aPageThatNeverRendersSaysSo(*capture, folder.path());
  std::println("pdf-pages-tiles: all checks passed");
  return 0;
}
