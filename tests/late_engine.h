#pragma once

#include "incant/engine_path.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace luciole::test {
  // Has the engines this process starts from now on answer late, by the stand-in in late_engine.cpp. There must be an
  // engine, and none may run yet.
  class LateEngine {
  public:
    LateEngine() {
      const auto real = incant::findEngine(incant::EnginePlaces::fromProcess());
      TEST_CHECK(real.has_value());
      TEST_CHECK(::setenv("LATE_ENGINE_REAL", real->c_str(), 1) == 0);
      TEST_CHECK(::setenv("LATE_ENGINE_TIMES", times().c_str(), 1) == 0);
      TEST_CHECK(::setenv("INCANT_ENGINE", LATE_ENGINE, 1) == 0);
      delay(0, 0, 0);
    }

    // Each answer from now on comes so many milliseconds after the engine gave it, but not before the one
    // before it.
    void delay(int least, int most, unsigned seed) const {
      const auto next = times().native() + ".next";
      std::ofstream(next) << std::format("{} {} {}\n", least, most, seed);
      std::filesystem::rename(next, times());
    }

  private:
    std::filesystem::path times() const { return m_folder.path() / "times"; }
    TempFolder m_folder{"luciole-late-engine"};
  };
} // namespace luciole::test
