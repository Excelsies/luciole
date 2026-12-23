#include "incant/engine_path.h"

#include <cstdlib>
#include <format>
#include <system_error>
#include <unistd.h>

namespace luciole::incant {
  namespace {
    constexpr auto kProgram = "incant-engine";

    bool runnable(const std::filesystem::path& path) {
      std::error_code error;
      return std::filesystem::is_regular_file(path, error) && ::access(path.c_str(), X_OK) == 0;
    }
  } // namespace

  EnginePlaces EnginePlaces::fromProcess() {
    std::error_code error;
    const char* chosen = std::getenv("INCANT_ENGINE");
    return {
        .chosen = chosen != nullptr ? chosen : "",
        .beside = std::filesystem::read_symlink("/proc/self/exe", error).parent_path(),
        .libexec = LUCIOLE_LIBEXEC_DIR,
    };
  }

  std::expected<std::filesystem::path, std::string> findEngine(const EnginePlaces& places) {
    if (!places.chosen.empty()) {
      if (runnable(places.chosen)) {
        return places.chosen;
      }
      return std::unexpected(std::format("INCANT_ENGINE names {}, which cannot be run", places.chosen));
    }
    for (const auto& folder : {places.beside, places.libexec}) {
      if (!folder.empty() && runnable(folder / kProgram)) {
        return folder / kProgram;
      }
    }
    return std::unexpected(std::format("no {} in {} or {}", kProgram, places.beside.native(), places.libexec.native()));
  }
} // namespace luciole::incant
