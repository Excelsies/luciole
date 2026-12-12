#pragma once

#include "path_scope.h"
#include "test_check.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <vector>

// A program named `bat` in a private folder that comes first on the path, for tests of what runs the external
// highlighter and when. It is a real process: it notes each start in `runs` with the file name it was asked for, colors
// the whole text as a keyword, and, while a `hold` file exists, waits (at most half a minute) after writing `started`,
// then writes `done`.
namespace luciole::test {
  namespace fs = std::filesystem;

  class FakeBat {
  public:
    FakeBat()
        : m_dir(
              fs::temp_directory_path()
              / ("luciole-fake-bat-" + std::to_string(::getpid()) + "-" + std::to_string(s_next++))
          ) {
      fs::create_directories(m_dir);
      {
        std::ofstream script(m_dir / "bat");
        script << "#!/bin/sh\n"
                  "d=\"$(dirname \"$0\")\"\n"
                  "for a; do case \"$a\" in --file-name=*) name=\"${a#--file-name=}\";; esac; done\n"
                  "echo \"$name\" >> \"$d/runs\"\n"
                  "if [ -e \"$d/hold\" ]; then\n"
                  "  : > \"$d/started\"\n"
                  "  n=0\n"
                  "  while [ -e \"$d/hold\" ] && [ \"$n\" -lt 600 ]; do sleep 0.05; n=$((n + 1)); done\n"
                  "fi\n"
                  "for last; do :; done\n"
                  "printf '\\033[34m'\n"
                  "cat \"$last\"\n"
                  "printf '\\033[0m'\n"
                  ": > \"$d/done\"\n";
      }
      TEST_CHECK(::chmod((m_dir / "bat").c_str(), 0755) == 0);
      m_path.emplace(m_dir.string() + ":" + (g_getenv("PATH") != nullptr ? g_getenv("PATH") : ""));
    }
    ~FakeBat() {
      m_path.reset();
      std::error_code ignored;
      fs::remove_all(m_dir, ignored);
    }
    FakeBat(const FakeBat&) = delete;
    FakeBat& operator=(const FakeBat&) = delete;
    FakeBat(FakeBat&&) = delete;
    FakeBat& operator=(FakeBat&&) = delete;

    // The file name each start was asked for with --file-name=, in start order.
    std::vector<std::string> names() const {
      std::ifstream runs(m_dir / "runs");
      std::vector<std::string> found;
      for (std::string line; std::getline(runs, line);) {
        found.push_back(line);
      }
      return found;
    }
    // How many times the program was started.
    std::size_t starts() const { return names().size(); }
    // Makes the next runs wait after they start, until release().
    void hold() { std::ofstream(m_dir / "hold") << "x"; }
    void release() {
      std::error_code ignored;
      fs::remove(m_dir / "hold", ignored);
    }
    bool started() const { return fs::exists(m_dir / "started"); }
    bool done() const { return fs::exists(m_dir / "done"); }

  private:
    inline static std::uint32_t s_next = 0;
    fs::path m_dir;
    std::optional<PathScope> m_path;
  };
} // namespace luciole::test
