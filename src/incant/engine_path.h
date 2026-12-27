#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace luciole::incant {
  struct EnginePlaces {
    std::string chosen;                // INCANT_ENGINE; empty for none
    std::filesystem::path beside;      // the folder of Luciole's own executable
    std::filesystem::path libexec;     // Luciole's folder for programs it runs itself
    static EnginePlaces fromProcess(); // of this process and its environment
  };

  // The engine program: the chosen one, else incant-engine beside the executable, else in the libexec folder. A chosen
  // one that cannot be run is an error, never a reason to look further. The error is for the log.
  std::expected<std::filesystem::path, std::string> findEngine(const EnginePlaces& places);
} // namespace luciole::incant
