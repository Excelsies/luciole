#include "fs/file_metadata.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <print>
#include <string>

// A system whose type database has no description of a picture format: its name in words stands in for the generic
// "<type> type" text. The database is read once, at the first question, so this program changes where it looks before
// it asks anything.
namespace {
  std::string describe(const char* type) {
    return luciole::fileTypeDescription(luciole::FileType::Regular, false, luciole::InternedText(std::string(type)));
  }
} // namespace

int main() {
  const luciole::test::TempFolder folder("file-type-description-generic");
  std::filesystem::create_directories(folder.path() / "mime");
  TEST_CHECK(::setenv("XDG_DATA_DIRS", folder.path().c_str(), 1) == 0);
  TEST_CHECK(::setenv("XDG_DATA_HOME", folder.path().c_str(), 1) == 0);
  TEST_CHECK(describe("image/fits") == "FITS picture");
  TEST_CHECK(describe("image/x-miff") == "MIFF picture");
  TEST_CHECK(describe("image/x-portable-arbitrarymap") == "PAM picture");
  // A type that is no picture of the application's has only what the system says, which here is no more than the type.
  const auto other = describe("application/x-luciole-nothing-known");
  if (!other.contains("application/x-luciole-nothing-known")) {
    std::println(stderr, "an unknown type is described as '{}'", other);
  }
  TEST_CHECK(other.contains("application/x-luciole-nothing-known"));
  std::println("file-type-description-generic: all checks passed");
  return 0;
}
