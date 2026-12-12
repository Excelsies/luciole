#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "installed_helpers.h"
#include "render/scene/image_node.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/workbench/status_badge.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <thread>

// A format the Workbench answers with a sentence shows an installed thumbnailer's picture in its place when one is
// registered for the file's type: on the page's card, zoomed with the size control, with no sentence before the
// answer; a failing helper, a stalled one and no helper at all leave the sentence. Real helper programs under
// Bubblewrap, private data folders, a real column preview drawn offscreen.
namespace {
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;
  namespace helpers = luciole::test::helpers;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  const std::string kIllustrator = "%!PS-Adobe-3.0\n%%Creator: test\n";
  const std::string kFbx = std::string("Kaydara FBX Binary  \0not read", 29);
  const std::string kWords = "just some words, nothing more\n";
  const std::string kSwf = "FWS\x09 a movie";
  const std::string kUnread = "application/octet-stream";
  const std::string kPostScript = "%!PS-Adobe-3.0\n%%EOF\n";

  void addFile(Rig& rig, std::string_view name, std::string_view bytes) {
    luciole::test::preview::writeFile(rig.files.folder() / name, bytes);
    const auto location = luciole::Location::fromPath((rig.files.folder() / name).native());
    for (int round = 0; round < 4000 && !luciole::rowOf(rig.browser.model(), location); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(luciole::rowOf(rig.browser.model(), location).has_value());
  }

  void
  until(Rig& rig, const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      std::println(stderr, "no result for the wait at line {}", where.line());
    }
    TEST_CHECK(done());
  }

  bool failed(const Rig& rig) {
    return rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Failed;
  }

  const AnimatedImageView* picture(const Rig& rig) {
    return dynamic_cast<const AnimatedImageView*>(rig.view->content());
  }

  // The picture of the helper stands in the place of the sentence, and no sentence shows before it.
  void aHelperPictureReplacesTheSentence(Rig& rig) {
    addFile(rig, "paint.ai", kIllustrator);
    rig.show("paint.ai");
    until(rig, [&] {
      TEST_CHECK(rig.view->message().empty()); // the answer is waited for, not guessed
      return rig.shown() && picture(rig) != nullptr;
    });
    TEST_CHECK(rig.preview->load()->status() == luciole::ColumnPreviewStatus::Shown);
    TEST_CHECK(std::string(rig.view->statusBadge().label->text()).empty());
    // The picture is the helper's thumbnail, not the file's own size, so no size is stated.
    TEST_CHECK(!rig.preview->load()->facts().pixels.has_value());
    // The size control zooms it as it zooms every picture.
    double atHundred = 0;
    for (const int percent : {100, 70, 300}) {
      rig.preview->setPreviewSize(percent);
      (void)rig.settle(kWidth, kHeight, 1);
      TEST_CHECK(picture(rig) != nullptr);
      const double width = picture(rig)->image().width();
      if (percent == 100) {
        atHundred = width;
        TEST_CHECK(atHundred > 0);
      } else {
        const double want = atHundred * percent / 100;
        TEST_CHECK(std::fabs(width - want) < std::max(0.02, want * 0.01));
      }
    }
    rig.preview->setPreviewSize(100);
  }

  // A helper that fails leaves the sentence of the format, as without a helper.
  void aFailingHelperKeepsTheSentence(Rig& rig) {
    addFile(rig, "scene.fbx", kFbx);
    rig.show("scene.fbx");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This is an FBX model, which this build cannot show.");
    TEST_CHECK(std::string(rig.view->statusBadge().label->text()) == "Unsupported");
    TEST_CHECK(rig.view->content() == nullptr);
  }

  // A helper that fails for a format with no signature leaves its sentence; the bytes get no second look, though they
  // read as text. The type is the one the listing gives before it has read the file: once it has, the words are
  // text/plain and the file is a text preview, with no notice at all.
  void aFailingHelperGetsNoSecondLook(Rig& rig) {
    addFile(rig, "clip.g722", kWords);
    rig.show("clip.g722", kUnread);
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This is a G.722 sound file, which this build cannot play.");
    TEST_CHECK(!rig.view->noteLabel().visible() && rig.view->content() == nullptr);
  }

  // While a helper runs the preview is loading, with no sentence and no picture; when it runs out of time the
  // sentence shows.
  void aStalledHelperShowsLoadingThenTheSentence(Rig& rig) {
    ::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", "600", 1);
    addFile(rig, "movie.swf", kSwf);
    rig.show("movie.swf");
    bool loading = false;
    until(rig, [&] {
      loading = loading
          || (rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Loading);
      TEST_CHECK(rig.view->message().empty() || failed(rig));
      return failed(rig);
    });
    ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    TEST_CHECK(loading);
    TEST_CHECK(rig.view->message() == "This is a Flash movie, which this build cannot play.");
    TEST_CHECK(std::string(rig.view->statusBadge().label->text()) == "Unsupported");
  }

  // With no helper registered the sentence shows once the answer is known.
  void noHelperKeepsTheSentence(Rig& rig) {
    addFile(rig, "page.ps", kPostScript);
    rig.show("page.ps");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->message() == "This is a PostScript document, which this build cannot show.");
  }

  // A notice asks for no frame while the service has not told which helpers exist; the answer reaches the load through
  // the service's callback alone, and the sentence shows without any other input.
  void aWaitingNoticeAsksForNoFrameUntilTheServiceAnswers(Rig& rig) {
    addFile(rig, "waiting.dfpwm", "bytes");
    luciole::ColumnPreviewRequest request;
    for (const auto id : rig.browser.model().rows()) {
      if (rig.browser.model().entry(id)->name == "waiting.dfpwm") {
        request.entry = *rig.browser.model().entry(id);
      }
    }
    TEST_CHECK(request.entry.name == "waiting.dfpwm");
    request.kind = luciole::ColumnPreviewKind::Notice;
    // A format known by name alone is decided at once, before the service has told anything.
    request.entry.contentType = ""; // unknown, and no helper is registered for it
    const std::string type(request.entry.contentType.value_or(""));
    luciole::ThumbnailService service; // its discovery of helpers has not finished
    int asked = 0;
    int askedBeforeTheAnswer = 0;
    const auto ask = [&] {
      ++asked;
      askedBeforeTheAnswer += service.installedThumbnailer(type).has_value() ? 0 : 1;
    };
    service.setChangedCallback(ask);
    luciole::ColumnPreviewView view;
    const auto load = luciole::startColumnPreviewLoad(
        view, request, luciole::WorkbenchPreviewWorkers{.text = &rig.text, .thumbnails = &service}, ask
    );
    TEST_CHECK(load != nullptr);
    // Only a frame that was asked for is drawn, as in the application.
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (load->status() != luciole::ColumnPreviewStatus::Failed && Clock::now() < deadline) {
      Rig::pump();
      if (asked > 0) {
        asked = 0;
        load->update();
        service.endFrame();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(load->status() == luciole::ColumnPreviewStatus::Failed);
    TEST_CHECK(view.message() == "This is a DFPWM sound file, which this build cannot play.");
    TEST_CHECK(askedBeforeTheAnswer == 0);
  }

  // With thumbnails set to Never no helper runs, so the sentence of the format shows.
  void noHelperPictureWhenThumbnailsAreOff(Rig& rig) {
    addFile(rig, "paint-off.ai", kIllustrator);
    rig.thumbnails.setOptions({.policy = luciole::ThumbnailPolicy::Never});
    rig.show("paint-off.ai");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->content() == nullptr && !rig.view->message().empty());
    TEST_CHECK(std::string(rig.view->statusBadge().label->text()) == "Unsupported");
    rig.thumbnails.setOptions({});
  }

  // With thumbnails set to Never a picture load of a type only a helper reads shows no helper picture.
  void noHelperPictureInAPictureLoadWhenThumbnailsAreOff(Rig& rig) {
    addFile(rig, "paint-load.ai", kIllustrator);
    luciole::ColumnPreviewRequest request;
    for (const auto id : rig.browser.model().rows()) {
      if (rig.browser.model().entry(id)->name == "paint-load.ai") {
        request.entry = *rig.browser.model().entry(id);
      }
    }
    TEST_CHECK(request.entry.name == "paint-load.ai");
    request.kind = luciole::ColumnPreviewKind::Picture;
    rig.thumbnails.setOptions({.policy = luciole::ThumbnailPolicy::Never});
    luciole::ColumnPreviewView view;
    const auto load = luciole::startColumnPreviewLoad(
        view, request, luciole::WorkbenchPreviewWorkers{.text = &rig.text, .thumbnails = &rig.thumbnails}, [] {}
    );
    TEST_CHECK(load != nullptr);
    const auto deadline = Clock::now() + std::chrono::seconds(3);
    while (load->status() == luciole::ColumnPreviewStatus::Loading && Clock::now() < deadline) {
      Rig::pump();
      load->update();
      rig.thumbnails.endFrame();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // The file goes back to the page's own preview, as before the merge, not to a helper's picture.
    TEST_CHECK(load->status() == luciole::ColumnPreviewStatus::Still);
    rig.thumbnails.setOptions({});
  }

  // A missing Bubblewrap leaves the sentence: the helper is registered but cannot be run.
  void
  aMissingSandboxLeavesTheSentence(::test::SceneCapture& capture, const luciole::test::preview::PreviewFiles& files) {
    const std::string path = std::getenv("PATH") != nullptr ? std::getenv("PATH") : "";
    const auto empty = files.home() / "no-programs";
    std::filesystem::create_directories(empty);
    TEST_CHECK(::setenv("PATH", empty.c_str(), 1) == 0);
    Rig rig(capture, files);
    const auto type = helpers::mimeOf("paint.ai", kIllustrator);
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!rig.thumbnails.installedThumbnailer(type).has_value() && Clock::now() < deadline) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(::setenv("PATH", path.c_str(), 1) == 0);
    TEST_CHECK(rig.thumbnails.installedThumbnailer(type) == std::optional(true));
    addFile(rig, "paint-nosandbox.ai", kIllustrator);
    rig.show("paint-nosandbox.ai");
    until(rig, [&] { return failed(rig); });
    TEST_CHECK(rig.view->content() == nullptr && !rig.view->message().empty());
    TEST_CHECK(std::string(rig.view->statusBadge().label->text()) == "Unsupported");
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
  const luciole::test::preview::PreviewFiles files;
  const auto data = files.home();
  helpers::install(data, "kra-helper", helpers::mimeOf("paint.ai", kIllustrator), helpers::picture(64, 32));
  helpers::install(data, "fbx-helper", helpers::mimeOf("scene.fbx", kFbx), "exit 1\n");
  helpers::install(data, "g722-helper", kUnread, "exit 1\n");
  helpers::install(data, "swf-helper", helpers::mimeOf("movie.swf", kSwf), "sleep 30\n");
  // The cases that run a helper need Bubblewrap; the rest run everywhere.
  const bool sandbox = helpers::sandboxWorks();
  {
    Rig rig(*capture, files);
    noHelperKeepsTheSentence(rig);
    aWaitingNoticeAsksForNoFrameUntilTheServiceAnswers(rig);
    if (sandbox) {
      aHelperPictureReplacesTheSentence(rig);
      aFailingHelperKeepsTheSentence(rig);
      aFailingHelperGetsNoSecondLook(rig);
      aStalledHelperShowsLoadingThenTheSentence(rig);
      noHelperPictureWhenThumbnailsAreOff(rig);
      noHelperPictureInAPictureLoadWhenThumbnailsAreOff(rig);
    }
  }
  aMissingSandboxLeavesTheSentence(*capture, files);
  if (!sandbox) {
    std::println("skipped: Bubblewrap isolation unavailable, so the cases that run a helper did not run");
    return ::test::kSkipExitCode;
  }
  std::println("column-preview-helper: all checks passed");
  return 0;
}
