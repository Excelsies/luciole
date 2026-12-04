#include "test_check.h"
#include "ui/workbench/column_preview_charsets.h"

#include <format>
#include <string>

// The encodings chosen for files: kept per file and valid only for the file as it was when chosen.
namespace {
  using luciole::ColumnPreviewCharsets;
  using luciole::ColumnPreviewFileStamp;

  const ColumnPreviewFileStamp kStamp{.size = 120, .modified = 1000};

  void keepsAChoicePerFile() {
    ColumnPreviewCharsets charsets;
    TEST_CHECK(charsets.of("file:///a.txt", kStamp).empty());
    charsets.choose("file:///a.txt", kStamp, "KOI8-R");
    charsets.choose("file:///b.txt", kStamp, "BIG5");
    TEST_CHECK(charsets.of("file:///a.txt", kStamp) == "KOI8-R" && charsets.of("file:///b.txt", kStamp) == "BIG5");
    charsets.choose("file:///a.txt", kStamp, "EUC-JP");
    TEST_CHECK(charsets.of("file:///a.txt", kStamp) == "EUC-JP" && charsets.size() == 2);
    charsets.choose("file:///a.txt", kStamp, {});
    TEST_CHECK(charsets.of("file:///a.txt", kStamp).empty() && charsets.size() == 1);
  }

  void ignoresAChoiceForAChangedFile() {
    ColumnPreviewCharsets charsets;
    charsets.choose("file:///a.txt", kStamp, "KOI8-R");
    TEST_CHECK(charsets.of("file:///a.txt", {.size = 121, .modified = 1000}).empty());
    TEST_CHECK(charsets.of("file:///a.txt", {.size = 120, .modified = 1001}).empty());
    TEST_CHECK(charsets.of("file:///a.txt", {.size = std::nullopt, .modified = 1000}).empty());
    TEST_CHECK(charsets.of("file:///a.txt", kStamp) == "KOI8-R");
  }

  void forgetsTheOldestPastItsLimit() {
    ColumnPreviewCharsets charsets;
    for (std::size_t i = 0; i < ColumnPreviewCharsets::kLimit + 5; ++i) {
      charsets.choose(std::format("file:///{}.txt", i), kStamp, "KOI8-R");
    }
    TEST_CHECK(charsets.size() == ColumnPreviewCharsets::kLimit);
    TEST_CHECK(charsets.of("file:///0.txt", kStamp).empty());
    TEST_CHECK(charsets.of(std::format("file:///{}.txt", ColumnPreviewCharsets::kLimit + 4), kStamp) == "KOI8-R");
  }

  // A file replaced by another with the same size and second differs by its inode or its time to the nanosecond.
  void ignoresAnotherFileOfTheSameSizeAndSecond() {
    ColumnPreviewCharsets charsets;
    const ColumnPreviewFileStamp stamp{
        .size = 120, .modified = 1000, .inode = 77, .modifiedNanoseconds = 500, .device = 3
    };
    charsets.choose("file:///a.txt", stamp, "KOI8-R");
    TEST_CHECK(charsets.of("file:///a.txt", stamp) == "KOI8-R");
    auto other = stamp;
    other.inode = 78;
    TEST_CHECK(charsets.of("file:///a.txt", other).empty());
    other = stamp;
    other.modifiedNanoseconds = 501;
    TEST_CHECK(charsets.of("file:///a.txt", other).empty());
    other = stamp;
    other.device = 4;
    TEST_CHECK(charsets.of("file:///a.txt", other).empty());
  }
} // namespace

int main() {
  ignoresAnotherFileOfTheSameSizeAndSecond();
  keepsAChoicePerFile();
  ignoresAChoiceForAChangedFile();
  forgetsTheOldestPastItsLimit();
  return 0;
}
