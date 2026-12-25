#pragma once

#include "fs/cancel_token.h"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  struct FormatterLimits {
    std::size_t output = 0; // bytes
    std::chrono::milliseconds time{0};
  };

  // Blocking; run on a worker. Gives `text` to the program on its standard input and returns what it writes to its
  // standard output when it ends with 0 and that is text; else one plain sentence says why not. `command` is the
  // program, by an absolute path or by a name that is looked for in the absolute folders of PATH, and its arguments,
  // in which {file} stands for the path of `file`. No shell takes part. It works in the file's folder, in a process
  // group of its own, and nothing of that group is left when this returns: it is killed when the program ends, goes
  // past a limit or is cancelled. A process that left the group, as one in a session of its own, runs on; what the
  // program wrote before its end counts all the same. When this process is killed, so is the program, but not what the
  // program started.
  std::expected<std::string, std::string> runFormatter(
      const std::vector<std::string>& command, const std::filesystem::path& file, std::string_view text,
      const FormatterLimits& limits, const CancelToken& token
  );
} // namespace luciole
