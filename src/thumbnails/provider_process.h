#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <gio/gio.h>
#include <string>
#include <vector>

namespace luciole {
  // Private writable memory per helper. This, not a pixel count, bounds how large a source image can be decoded.
  inline constexpr std::uint64_t kProviderMemoryBytes = 768U * 1024U * 1024U;
  // What runProviderProcess says when it stopped the helper for taking too long: the wall-clock limit passed or the
  // CPU limit killed it.
  inline constexpr const char* kProviderTimedOut = "thumbnail provider timed out";
  // LUCIOLE_PROVIDER_TIMEOUT_MS, when set, caps the wall-clock limit of every helper (a malformed value fails the run).
  // Worker-only execution with descriptor 3 as input and CPU, memory, time and file limits.
  // Optional stdout capture duplicates the supplied descriptor; the caller retains ownership. `data` is a second
  // descriptor the program gets as descriptor 4, and `errors` captures its stderr, which is silenced without it.
  std::expected<void, std::string> runProviderProcess(
      std::vector<std::string> args, int input, GCancellable* cancellable, std::uint64_t fileBytes = 8U * 1024U * 1024U,
      unsigned maxCpus = 0, int output = -1, std::chrono::milliseconds timeout = std::chrono::seconds(8), int data = -1,
      int errors = -1
  );
} // namespace luciole
