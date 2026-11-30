#pragma once

#include "temp_folder.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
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
        const auto path = m_folder.path() / tool;
        std::ofstream(path) << "#!/bin/sh\nexec sleep 30\n";
        TEST_CHECK(::chmod(path.c_str(), 0755) == 0);
      }
      const char* path = std::getenv("PATH");
      m_path = path != nullptr ? path : "";
      TEST_CHECK(::setenv("PATH", (m_folder.path().native() + ":" + m_path).c_str(), 1) == 0);
      TEST_CHECK(::setenv("LUCIOLE_PROVIDER_TIMEOUT_MS", std::to_string(limitMs).c_str(), 1) == 0);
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
    TempFolder m_folder;
    std::string m_path;
  };
} // namespace luciole::test
