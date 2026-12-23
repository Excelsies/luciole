#pragma once

#include "own_picture_support.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <functional>
#include <new>
#include <print>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

// The header-field boundary table of the readers of the application's own formats: every numeric field of a valid file
// is set to the values around the edges of its width, and every pair of the fields that make a size to a short list of
// them. Each case runs in a child process, so a crash is one failing case among the others. A case passes when the
// decode ends in a picture inside the pixel budget or in an error, takes no more memory than the file could fill, and
// does not stop on a signal. No request may be larger than a picture of the budget twice over. Include this header in
// one translation unit of a test: it replaces operator new.
namespace luciole::test::own::table {
  constexpr std::uint64_t kTableBudget = 64'000'000;
  // The largest request the table allows a decode, per byte of the file: 8-bit data a run-length coding expands about
  // 256 times at most (a run of 63 or 127 bytes of 4 samples). A 1-bit file expands more (a run of 8 pixels a bit), so
  // the bound holds for the fixtures here, which are 8 bit or small, and is no proof for every file.
  constexpr std::uint64_t kMostPerByte = 256;
  constexpr std::uint64_t kSlack = 1 << 20;
  // The most any one request may be: the picture at the largest size the budget allows, as RGBA, and as much again
  // for what a reader keeps beside it.
  constexpr std::uint64_t kMostRequest = 8 * kTableBudget + kSlack;

  // The largest single request for memory made since the last reset.
  inline std::uint64_t g_largestRequest = 0;

  struct Field {
    std::string name;
    std::size_t offset;
    unsigned width;    // bytes
    bool size = false; // takes part in the pairs: it is, or scales, a size
  };

  // A valid file and where its numbers are.
  struct Binary {
    std::string name;
    std::string_view type;
    Bytes valid;
    bool bigEndian;
    std::vector<Field> fields;
  };

  // A valid file made from numbers, which the table replaces one by one and two by two.
  struct Text {
    std::string name;
    std::string_view type;
    std::vector<std::string> fields;
    std::vector<long long> base;
    std::function<Bytes(const std::vector<long long>&)> make;
  };

  inline std::vector<std::uint64_t> boundaries(unsigned width) {
    switch (width) {
    case 1:
      return {0, 1, 0x7F, 0x80, 0xFF};
    case 2:
      return {0, 1, 0x7FFF, 0x8000, 0xFFFF};
    default:
      return {0, 1, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    }
  }

  inline std::vector<std::uint64_t> pairValues(unsigned width) {
    switch (width) {
    case 1:
      return {0, 1, 0x80, 0xFF};
    case 2:
      return {0, 1, 0x8000, 0xFFFF};
    default:
      return {0, 1, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF};
    }
  }

  // `count` bytes of a pattern that is not zero, appended.
  inline void fill(Bytes& out, std::size_t count, std::uint8_t first = 0x10) {
    for (std::size_t i = 0; i < count; ++i) {
      out.push_back(static_cast<std::uint8_t>(first + (i * 7) % 0x70));
    }
  }

  inline void patch(Bytes& bytes, const Field& field, std::uint64_t value, bool bigEndian) {
    for (unsigned i = 0; i < field.width; ++i) {
      const unsigned shift = 8 * (bigEndian ? field.width - 1 - i : i);
      bytes[field.offset + i] = static_cast<std::uint8_t>(value >> shift);
    }
  }

  // What is wrong with the decode of `bytes`, or empty. Runs in a child.
  inline std::string verdict(const Bytes& bytes, std::string_view type) {
    g_largestRequest = 0;
    alarm(20);
    std::string wrong;
    try {
      const auto image = luciole::decodeRasterImage(bytes, 64, kTableBudget, nullptr, type, true);
      if (image) {
        const auto pixels =
            static_cast<std::uint64_t>(image->sourceWidth) * static_cast<std::uint64_t>(image->sourceHeight);
        if (image->width < 1 || image->height < 1 || pixels < 1 || pixels > kTableBudget) {
          wrong = "a picture of " + std::to_string(image->sourceWidth) + "x" + std::to_string(image->sourceHeight);
        } else if (
            image->rgba.size() != static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 4
        ) {
          wrong = "pixels that do not fill the picture";
        }
      } else if (image.error().empty()) {
        wrong = "an error without a sentence";
      }
    } catch (const std::exception& error) {
      wrong = std::string("an exception: ") + error.what();
    } catch (...) {
      wrong = "an exception";
    }
    if (wrong.empty() && (g_largestRequest > bytes.size() * kMostPerByte + kSlack || g_largestRequest > kMostRequest)) {
      wrong = "a request for "
          + std::to_string(g_largestRequest)
          + " bytes of memory for a file of "
          + std::to_string(bytes.size());
    }
    return wrong;
  }

  struct Report {
    unsigned cases = 0, failed = 0;
  };

  // Runs one case in a child and prints what is wrong with it.
  inline void run(Report& report, const std::string& label, const Bytes& bytes, std::string_view type) {
    ++report.cases;
    int channel[2];
    TEST_CHECK(pipe(channel) == 0);
    std::fflush(nullptr);
    const pid_t child = fork();
    TEST_CHECK(child >= 0);
    if (child == 0) {
      close(channel[0]);
      const auto wrong = verdict(bytes, type);
      const auto written = write(channel[1], wrong.data(), wrong.size());
      _exit(written == static_cast<ssize_t>(wrong.size()) && wrong.empty() ? 0 : 3);
    }
    close(channel[1]);
    std::string wrong;
    char chunk[256];
    for (ssize_t got; (got = read(channel[0], chunk, sizeof chunk)) > 0;) {
      wrong.append(chunk, static_cast<std::size_t>(got));
    }
    close(channel[0]);
    int status = 0;
    TEST_CHECK(waitpid(child, &status, 0) == child);
    if (WIFSIGNALED(status)) {
      wrong = "the process ended on signal " + std::to_string(WTERMSIG(status));
    } else if (WEXITSTATUS(status) != 0 && wrong.empty()) {
      wrong = "the process exited with " + std::to_string(WEXITSTATUS(status));
    }
    if (!wrong.empty()) {
      ++report.failed;
      std::println(stderr, "FAIL {}: {}", label, wrong);
    }
  }

  inline void runBinary(Report& report, const Binary& file) {
    run(report, file.name + " as made", file.valid, file.type);
    for (const auto& field : file.fields) {
      for (const auto value : boundaries(field.width)) {
        auto bytes = file.valid;
        patch(bytes, field, value, file.bigEndian);
        run(report, std::format("{} {}={:#x}", file.name, field.name, value), bytes, file.type);
      }
    }
    for (std::size_t a = 0; a < file.fields.size(); ++a) {
      for (std::size_t b = a + 1; b < file.fields.size(); ++b) {
        const auto& first = file.fields[a];
        const auto& second = file.fields[b];
        if (!first.size || !second.size) {
          continue;
        }
        for (const auto x : pairValues(first.width)) {
          for (const auto y : pairValues(second.width)) {
            auto bytes = file.valid;
            patch(bytes, first, x, file.bigEndian);
            patch(bytes, second, y, file.bigEndian);
            run(report, std::format("{} {}={:#x} {}={:#x}", file.name, first.name, x, second.name, y), bytes,
                file.type);
          }
        }
      }
    }
  }

  inline void runText(Report& report, const Text& file) {
    const std::vector<long long> values{0,          1,          32767,      32768,       65535, 2147483647, 2147483648,
                                        4294967295, 4294967296, 9999999999, 99999999999, -1,    -2147483648};
    const std::vector<long long> few{0, 1, 32768, 4294967295, 4294967296, 99999999999, -1};
    run(report, file.name + " as made", file.make(file.base), file.type);
    for (std::size_t i = 0; i < file.fields.size(); ++i) {
      for (const auto value : values) {
        auto numbers = file.base;
        numbers[i] = value;
        run(report, std::format("{} {}={}", file.name, file.fields[i], value), file.make(numbers), file.type);
      }
    }
    for (std::size_t a = 0; a < file.fields.size(); ++a) {
      for (std::size_t b = a + 1; b < file.fields.size(); ++b) {
        for (const auto x : few) {
          for (const auto y : few) {
            auto numbers = file.base;
            numbers[a] = x;
            numbers[b] = y;
            run(report, std::format("{} {}={} {}={}", file.name, file.fields[a], x, file.fields[b], y),
                file.make(numbers), file.type);
          }
        }
      }
    }
  }

  inline int finish(const Report& report, std::string_view name) {
    std::println("{}: {} cases, {} failed", name, report.cases, report.failed);
    return report.failed == 0 ? 0 : 1;
  }
} // namespace luciole::test::own::table

// Every request for memory of the test is noted, so a case can say how much a decode asked for at once.
void* operator new(std::size_t size) {
  luciole::test::own::table::g_largestRequest =
      std::max<std::uint64_t>(luciole::test::own::table::g_largestRequest, size);
  if (void* memory = std::malloc(size == 0 ? 1 : size)) {
    return memory;
  }
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete[](void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
