#pragma once

#include "temp_folder.h"
#include "test_check.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <glib.h>
#include <string>
#include <system_error>

namespace luciole::test {
  // Whether `path` lies under the system temporary folder, where a test keeps everything it may touch.
  inline bool underTemp(const std::filesystem::path& path) {
    const auto temp = std::filesystem::temp_directory_path().lexically_normal();
    const auto normal = path.lexically_normal();
    return !path.empty() && std::ranges::mismatch(temp, normal).in1 == temp.end();
  }

  // Points XDG_DATA_DIRS at folders that mirror the process's original data directories entry by entry, in order,
  // except for `thumbnailers`: the thumbnailers installed on this machine are not found, while the MIME database and
  // the image loaders (glycin) still are. A test of installed thumbnailers puts its own under XDG_DATA_HOME.
  // Any number of rigs may call it: the mirror is made once and lasts until the process ends, so a folder removed
  // by one rig never leaves a later one without the MIME database. The per-user data folder, where discovery also
  // looks for thumbnailers, is a private one unless the rig already set it under the temporary folder; either way
  // the folders GLib reports are checked, so a rig that asked GLib for them earlier fails here, never reads a home.
  inline void noSystemData() {
    namespace fs = std::filesystem;
    static const std::string mirrored = [] {
      static const TempFolder under("luciole-system-data");
      const char* current = std::getenv("XDG_DATA_DIRS");
      const std::string roots = current != nullptr && current[0] != '\0' ? current : "/usr/local/share:/usr/share";
      std::string result;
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
        const auto mirror = under.path() / ("without-thumbnailers-" + std::to_string(count++));
        fs::create_directories(mirror, error);
        TEST_CHECK(!error);
        for (fs::directory_iterator entry(root, error), end; !error && entry != end; entry.increment(error)) {
          const auto name = entry->path().filename();
          if (name != "thumbnailers") {
            fs::create_symlink(entry->path(), mirror / name, error);
            TEST_CHECK(!error);
          }
        }
        error.clear();
        result += (result.empty() ? "" : ":") + mirror.native();
      }
      return result;
    }();
    TEST_CHECK(::setenv("XDG_DATA_DIRS", mirrored.c_str(), 1) == 0);
    const char* data = std::getenv("XDG_DATA_HOME");
    if (data == nullptr || !underTemp(data)) {
      static const TempFolder user("luciole-user-data");
      TEST_CHECK(::setenv("XDG_DATA_HOME", user.path().c_str(), 1) == 0);
    }
    TEST_CHECK(underTemp(g_get_user_data_dir()));
    for (const char* const* dir = g_get_system_data_dirs(); *dir != nullptr; ++dir) {
      TEST_CHECK(underTemp(*dir));
    }
  }
} // namespace luciole::test
