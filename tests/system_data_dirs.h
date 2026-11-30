#pragma once

#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace luciole::test {
  // Points XDG_DATA_DIRS at folders under `under` that mirror the current data directories entry by entry, in order,
  // except for `thumbnailers`: the thumbnailers installed on this machine are not found, while the MIME database and
  // the image loaders (glycin) still are. A test of installed thumbnailers puts its own under XDG_DATA_HOME.
  inline void noSystemData(const std::filesystem::path& under) {
    namespace fs = std::filesystem;
    const char* current = std::getenv("XDG_DATA_DIRS");
    const std::string roots = current != nullptr && current[0] != '\0' ? current : "/usr/local/share:/usr/share";
    std::string mirrored;
    std::error_code error;
    int count = 0;
    for (std::size_t from = 0; from <= roots.size();) {
      auto to = roots.find(':', from);
      to = to == std::string::npos ? roots.size() : to;
      const fs::path root = roots.substr(from, to - from);
      from = to + 1;
      if (root.empty() || !fs::is_directory(root, error)) {
        continue;
      }
      const auto mirror = under / ("system-data-without-thumbnailers-" + std::to_string(count++));
      fs::create_directories(mirror, error);
      TEST_CHECK(!error);
      for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error)) {
        const auto name = entry->path().filename();
        if (name != "thumbnailers" && !fs::is_symlink(mirror / name, error)) {
          fs::create_symlink(entry->path(), mirror / name, error);
          TEST_CHECK(!error);
        }
      }
      error.clear();
      mirrored += (mirrored.empty() ? "" : ":") + mirror.native();
    }
    TEST_CHECK(::setenv("XDG_DATA_DIRS", mirrored.c_str(), 1) == 0);
  }
} // namespace luciole::test
