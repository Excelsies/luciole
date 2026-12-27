#pragma once

#include "incant/engine.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace luciole::incant {
  // One search of a text for a regular expression, in an engine of its own. A pattern can take any time, and an engine
  // that is busy with one keeps every other text it holds waiting. This one gets a copy of the text, colors nothing,
  // and is killed when the search is destroyed, or about four seconds after it last did anything. Main thread only.
  class PatternSearch {
  public:
    static constexpr std::chrono::seconds kPatience{3};

    // `done` gets the Places, or the Failure, once and from the main loop; the search may be destroyed in it. A pattern
    // that is wrong is Refused, and one that took too long, or an engine that does not work, is Stopped.
    PatternSearch(
        const std::filesystem::path& program, std::string text, std::string_view pattern, const FindOptions& options,
        Engine::Handler done
    );
    ~PatternSearch();
    PatternSearch(const PatternSearch&) = delete;
    PatternSearch& operator=(const PatternSearch&) = delete;
    PatternSearch(PatternSearch&&) = delete;
    PatternSearch& operator=(PatternSearch&&) = delete;

    // The engine's process; 0 once it is gone.
    int pid() const noexcept { return m_engine ? m_engine->pid() : 0; }

  private:
    std::shared_ptr<Engine> m_engine;
    std::unique_ptr<Document> m_document; // gone before the engine
    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
  };
} // namespace luciole::incant
