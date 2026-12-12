#include "workbench_place_rig.h"

#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <print>
#include <string>
#include <sys/stat.h>

// The date in the column preview's facts line follows the time format setting, as the side preview's does, and a change
// of the setting reaches a preview that is already shown.
namespace {
  using namespace luciole::test::place;
  using luciole::TimeFormat;

  // 2026-11-18 09:30:00 UTC
  constexpr std::int64_t kModified = 1'794'994'200;

  void theDateFollowsTheTimeFormat(const luciole::test::preview::PreviewFiles& files, ::test::SceneCapture& capture) {
    const timespec stamp[2] = {{.tv_sec = kModified, .tv_nsec = 0}, {.tv_sec = kModified, .tv_nsec = 0}};
    TEST_CHECK(::utimensat(AT_FDCWD, (files.folder() / "notes.md").c_str(), stamp, 0) == 0);
    Rig rig(files, capture);
    rig.select("notes.md");
    rig.showsFile("notes.md");
    const auto facts = [&rig] { return rig.slot().factsLabel().text(); };
    TEST_CHECK(facts().contains("2026-11-18 09:30"));
    rig.preview->setTimeFormat(TimeFormat::Hour12);
    rig.frame();
    TEST_CHECK(facts().contains("2026-11-18 9:30 AM") && !facts().contains("09:30"));
    rig.preview->setTimeFormat(TimeFormat::Hour24);
    rig.frame();
    TEST_CHECK(facts().contains("2026-11-18 09:30") && !facts().contains("AM"));
  }
} // namespace

int main() {
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  ::setenv("TZ", "UTC", 1);
  ::tzset();
  static const luciole::test::preview::PreviewFiles files;
  theDateFollowsTheTimeFormat(files, *capture);
  std::println("workbench-preview-time: all checks passed");
  return 0;
}
