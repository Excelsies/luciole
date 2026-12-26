#pragma once

#include "fs/cancel_token.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

// Runs the git program for questions about a repository, in a way that starts nothing else, whatever the repository's
// configuration names: no hook, filter, text converter, external diff, file system monitor, pager, credential helper
// or transport. It writes nothing and asks nobody. Blocks, so it is for worker threads.
namespace luciole::git {
  struct Limits {
    std::size_t output = 0; // bytes of standard output
    std::chrono::milliseconds time{0};
    std::size_t complaint = 2000; // bytes of standard error that are kept
  };
  struct Output {
    int status = 0; // the exit status
    std::string bytes;
    std::string complaint; // the start of standard error
  };
  enum class RunProblem : std::uint8_t {
    NotStarted, // there is no git, or it could not be started
    TooMuch,    // more output than the limit allows
    TooLong,
    Cancelled,
    Broken, // it was ended by a signal, or its output could not be read
  };
  struct RunFailure {
    RunProblem problem = RunProblem::Broken;
    std::string detail; // for the log
  };

  // `git <arguments>` in this folder, which is absolute. Pathspecs are taken letter by letter. A program that goes past
  // a limit or is cancelled is killed.
  std::expected<Output, RunFailure>
  run(const std::filesystem::path& folder, const std::vector<std::string>& arguments, const Limits& limits,
      const CancelToken& token);
} // namespace luciole::git
