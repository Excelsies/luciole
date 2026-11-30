#pragma once

#include "temp_folder.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <string>
#include <sys/stat.h>

// Stand-ins for PDF tools found first on PATH that outlast the helper limit: a run that must time out does so by
// construction, never by being slower than a short limit. The real tools stay on PATH for the others.
namespace luciole::test {
  class SlowPdfTools {
  public:
    // The tools named here (`pdfinfo`, `pdftoppm`) sleep; the limit of the helpers is `limitMs`.
    SlowPdfTools(std::initializer_list<const char*> tools, int limitMs) : m_folder("luciole-slow-pdf-tools") {
      for (const char* tool : tools) {
        write(tool, "exec sleep 30\n");
      }
      start(limitMs);
    }
    // `pdftoppm` sleeps for a whole page asked at more than `side` pixels and is the real one for everything else.
    SlowPdfTools(int side, int limitMs) : m_folder("luciole-slow-pdf-tools") {
      const char* path = std::getenv("PATH");
      write(
          "pdftoppm",
          std::format(
              "real=$(PATH='{}' command -v pdftoppm)\nbig=0; whole=1; prev=\nfor a in \"$@\"; do\n"
              "  [ \"$prev\" = -scale-to ] && [ \"$a\" -gt {} ] && big=1\n  [ \"$a\" = -x ] && whole=0\n  prev=$a\n"
              "done\n[ $big = 1 ] && [ $whole = 1 ] && exec sleep 30\nexec \"$real\" \"$@\"\n",
              path != nullptr ? path : "", side
          )
      );
      start(limitMs);
    }
    ~SlowPdfTools() {
      ::setenv("PATH", m_path.c_str(), 1);
      ::unsetenv("LUCIOLE_PROVIDER_TIMEOUT_MS");
    }
    SlowPdfTools(const SlowPdfTools&) = delete;
    SlowPdfTools& operator=(const SlowPdfTools&) = delete;
    SlowPdfTools(SlowPdfTools&&) = delete;
    SlowPdfTools& operator=(SlowPdfTools&&) = delete;

  private:
    void write(const char* tool, const std::string& body) {
      const auto path = m_folder.path() / tool;
      std::ofstream(path) << "#!/bin/sh\n" << body;
      TEST_CHECK(::chmod(path.c_str(), 0755) == 0);
    }
    void start(int limitMs) {
      const char* path = std::getenv("PATH");
      m_path = path != nullptr ? path : "";
      TEST_CHECK(::setenv("PATH", (m_folder.path().native() + ":" + m_path).c_str(), 1) == 0);
      TEST_CHECK(::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", std::to_string(limitMs).c_str(), 1) == 0);
    }

    TempFolder m_folder;
    std::string m_path;
  };
} // namespace luciole::test
