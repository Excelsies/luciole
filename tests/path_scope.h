#pragma once

#include "test_check.h"

#include <glib.h>
#include <string>

namespace luciole::test {
  // The path programs are looked up in, for as long as it lives; the old one comes back on every way out of the scope.
  // "/nonexistent" is a system with none of them.
  class PathScope {
  public:
    explicit PathScope(const std::string& path) : m_before(g_getenv("PATH") != nullptr ? g_getenv("PATH") : "") {
      TEST_CHECK(g_setenv("PATH", path.c_str(), TRUE) != FALSE);
    }
    ~PathScope() { g_setenv("PATH", m_before.c_str(), TRUE); }
    PathScope(const PathScope&) = delete;
    PathScope& operator=(const PathScope&) = delete;
    PathScope(PathScope&&) = delete;
    PathScope& operator=(PathScope&&) = delete;

  private:
    std::string m_before;
  };
} // namespace luciole::test
