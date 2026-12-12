#pragma once

#include "test_check.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>

namespace luciole::test {
  // At most this many tries, 1 ms apart, for a change to show in a folder's modification time.
  inline constexpr int kMostStampTries = 200;

  // Creates the file `name` in `folder`, trying again after a pause until the folder's modification time differs
  // from before: a change within the clock's lag of the folder's last one can leave the time as it was. The file is
  // there at the end. Fails after kMostStampTries.
  inline void touchUntilStamped(const std::filesystem::path& folder, const std::string& name) {
    const auto before = std::filesystem::last_write_time(folder);
    for (int attempt = 0; attempt < kMostStampTries; ++attempt) {
      {
        std::ofstream out(folder / name, std::ios::binary);
        out << "x";
        TEST_CHECK(out.good());
      }
      if (std::filesystem::last_write_time(folder) != before) {
        return;
      }
      std::error_code error;
      TEST_CHECK(std::filesystem::remove(folder / name, error) && !error);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(false);
  }
} // namespace luciole::test
