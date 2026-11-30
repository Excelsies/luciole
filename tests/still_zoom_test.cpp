#include "font_fixture.h"
#include "scene_capture.h"
#include "system_data_dirs.h"
#include "temp_folder.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/file_icon_cache.h"
#include "thumbnails/font_preview.h"
#include "thumbnails/preview_service.h"
#include "thumbnails/thumbnail_service.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/workbench/column_preview_layout.h"
#include "ui/workbench/column_preview_page.h"
#include "ui/workbench/list_rows.h"

#include <chrono>
#include <filesystem>
#include <glib.h>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <vector>

// The page's own preview of a font sheet in the Workbench draws one picture for one size: coming to a size from a
// larger or a smaller one gives the very pixels a fresh view of that size gives.
namespace {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;

  constexpr int kWidth = 460;
  constexpr int kHeight = 420;

  luciole::DirectoryEntry entryOf(const fs::path& path) {
    luciole::DirectoryEntry result{
        .id = 1,
        .place = luciole::Location::fromPath(path.native()),
        .name = path.filename().native(),
        .size = std::nullopt,
        .modifiedSeconds = std::nullopt
    };
    result.setDisplayName(result.name);
    result.type = luciole::FileType::Regular;
    result.contentType = "font/ttf";
    struct stat info{};
    TEST_CHECK(::lstat(path.c_str(), &info) == 0);
    result.size = static_cast<std::uint64_t>(info.st_size);
    result.modifiedSeconds = static_cast<std::uint64_t>(info.st_mtim.tv_sec);
    return result;
  }

  // A thumbnail service, a preview service and a page, driven as the Workbench's controller drives them.
  struct Rig {
    ::test::SceneCapture& capture;
    luciole::ThumbnailService thumbnails;
    luciole::PreviewService preview{thumbnails};
    luciole::FileIconCache icons;
    luciole::ColumnPreviewPage page{icons};
    luciole::DirectoryEntry entry;

    Rig(::test::SceneCapture& rig, const fs::path& font) : capture(rig), entry(entryOf(font)) {
      thumbnails.setChangedCallback([this] { preview.thumbnailsChanged(); });
      page.setTextSize(luciole::quietTextSize(Style::fontSizeBody, 0));
    }

    // Shows the font at `percent` and draws until the sheet asked for that size is on the page.
    ::test::GlPixels at(int percent) {
      const float zoom = static_cast<float>(percent) / 100;
      page.setScale(zoom);
      const auto deadline = Clock::now() + std::chrono::seconds(10);
      ::test::GlPixels pixels;
      for (;;) {
        while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
        }
        const auto& current = preview.snapshot();
        const auto* sheet = current.image && current.image->pixels ? &*current.image->pixels : nullptr;
        const auto layout =
            luciole::columnImageLayout(sheet ? sheet->width : 0, sheet ? sheet->height : 0, kWidth, 1, zoom);
        preview.show(entry, layout.pixels, nullptr, true);
        thumbnails.endFrame();
        page.sync(preview.snapshot(), kWidth);
        pixels = capture.capture(page, kWidth, kHeight, 1);
        const auto expected =
            luciole::ThumbnailService::pixelSizeClass(layout.pixels, luciole::ThumbnailPurpose::Preview);
        if (sheet != nullptr && sheet->width == expected && !preview.busy()) {
          break;
        }
        TEST_CHECK(Clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      for (int i = 0; i < 3; ++i) {
        pixels = capture.capture(page, kWidth, kHeight, 1);
      }
      return pixels;
    }
  };

  int differing(const ::test::GlPixels& a, const ::test::GlPixels& b) {
    TEST_CHECK(a.width == b.width && a.height == b.height);
    int count = 0;
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
      count += a.rgba[i] != b.rgba[i] || a.rgba[i + 1] != b.rgba[i + 1] || a.rgba[i + 2] != b.rgba[i + 2] ? 1 : 0;
    }
    return count;
  }

  void oneSizeIsOnePicture(::test::SceneCapture& capture, const fs::path& font) {
    const auto fresh = Rig(capture, font).at(100);
    {
      Rig rig(capture, font);
      (void)rig.at(100);
      (void)rig.at(300);
      TEST_CHECK(differing(rig.at(100), fresh) == 0); // 300% and back with the reset button
    }
    {
      Rig rig(capture, font);
      (void)rig.at(70);
      TEST_CHECK(differing(rig.at(100), fresh) == 0); // 70% and on with the larger button
    }
    {
      Rig rig(capture, font);
      const auto large = rig.at(300);
      TEST_CHECK(differing(rig.at(300), large) == 0);
      (void)rig.at(100);
      TEST_CHECK(differing(rig.at(300), large) == 0); // and back up
    }
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--font-preview-worker") {
    return luciole::runFontPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  const luciole::test::TempFolder folder("still-zoom");
  luciole::test::noSystemData(folder.path());
  const auto fonts = luciole::test::fonts::findFonts("still-zoom");
  const auto truetype = fonts.find("TrueType");
  if (truetype == fonts.end()) {
    std::println("skipped: no TrueType font");
    return ::test::kSkipExitCode;
  }
  const auto font = folder.path() / "Sheet font.ttf";
  fs::copy_file(truetype->second, font);
  oneSizeIsOnePicture(*capture, font);
  std::println("still-zoom: all checks passed");
  return 0;
}
