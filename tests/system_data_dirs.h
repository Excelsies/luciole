#pragma once

#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace luciole::test {
  // Points XDG_DATA_DIRS at a folder under `under` that links every entry of the current data directories except
  // `thumbnailers`, so the thumbnailers installed on this machine are not found while the MIME database and the image
  // loaders (glycin) still are. A test of installed thumbnailers puts its own under XDG_DATA_HOME.
  inline void noSystemData(const std::filesystem::path& under) {
    namespace fs = std::filesystem;
    const auto farm = under / "system-data-without-thumbnailers";
    std::error_code error;
    fs::create_directories(farm, error);
    TEST_CHECK(!error);
    const char* current = std::getenv("XDG_DATA_DIRS");
    const std::string roots = current != nullptr && current[0] != '\0' ? current : "/usr/local/share:/usr/share";
    for (std::size_t from = 0; from <= roots.size();) {
      auto to = roots.find(':', from);
      to = to == std::string::npos ? roots.size() : to;
      const fs::path root = roots.substr(from, to - from);
      from = to + 1;
      if (root.empty() || !fs::is_directory(root, error)) {
        continue;
      }
      for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error)) {
        const auto name = entry->path().filename();
        if (name != "thumbnailers" && !fs::exists(farm / name, error) && !fs::is_symlink(farm / name, error)) {
          fs::create_symlink(entry->path(), farm / name, error);
          TEST_CHECK(!error);
        }
      }
      error.clear();
    }
    TEST_CHECK(::setenv("XDG_DATA_DIRS", farm.c_str(), 1) == 0);
  }
} // namespace luciole::test
