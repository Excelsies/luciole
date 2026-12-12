// What the external highlighter costs per file: the text engine's phase 1 (read, decode, style) and the highlighter's
// phase 2 (a bat process and the recoloring), for files of 1, 8, 64 and 256 KiB. Fixtures are made in a private
// temporary folder. Prints one line per case. Exit 77 (skipped) when bat is not on PATH.
// Usage: luciole-text-highlighter-bench [runs]

#include "fs/gio_ptr.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/highlighter_colors.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <print>
#include <string>
#include <sys/resource.h>
#include <vector>

namespace {
  using Clock = std::chrono::steady_clock;
  namespace fs = std::filesystem;

  double childCpuMs() {
    rusage usage{};
    getrusage(RUSAGE_CHILDREN, &usage);
    const auto micros = [](const timeval& t) {
      return (static_cast<double>(t.tv_sec) * 1e6) + static_cast<double>(t.tv_usec);
    };
    return (micros(usage.ru_utime) + micros(usage.ru_stime)) / 1e3;
  }

  std::string repeated(const std::string& piece, std::size_t bytes) {
    std::string out;
    out.reserve(bytes + piece.size());
    while (out.size() < bytes) {
      out += piece;
    }
    return out;
  }

  struct Fixture {
    std::string name;
    std::string contentType;
    std::string piece;
  };

  const std::vector<Fixture> kFixtures{
      {"unknown.ex", "text/plain", "defmodule M do\n  def f(x), do: x + 1 # note\n  @s \"text\"\nend\n"},
      {"script", "text/plain", "#!/usr/bin/env bash\nfor f in *; do echo \"$f\"; done\n"},
      {"notes", "text/plain", "Some plain words that no grammar knows, one sentence per line.\n"},
      {"known.rs", "text/plain", "fn main() {\n    let x = 42; // note\n    println!(\"{}\", x);\n}\n"},
  };

  struct Stats {
    double median = 0;
    double p95 = 0;
  };

  Stats statsOf(std::vector<double> values) {
    std::ranges::sort(values);
    return {.median = values[values.size() / 2], .p95 = values[std::min(values.size() - 1, values.size() * 95 / 100)]};
  }
} // namespace

int main(int argc, char** argv) {
  const luciole::GString bat(g_find_program_in_path("bat"));
  if (!bat) {
    std::println("luciole-text-highlighter-bench: bat is not on PATH, nothing measured");
    return 77;
  }
  std::size_t runs = 30;
  if (argc > 1) {
    const std::string_view text = argv[1];
    if (std::from_chars(text.data(), text.data() + text.size(), runs).ec != std::errc{} || runs == 0) {
      std::println(stderr, "usage: {} [runs]", argv[0]);
      return EXIT_FAILURE;
    }
  }
  const luciole::GString made(g_dir_make_tmp("luciole-text-highlighter-bench-XXXXXX", nullptr));
  if (!made) {
    std::println(stderr, "no temporary folder");
    return EXIT_FAILURE;
  }
  const fs::path folder(made.get());
  std::println(
      "{:<12} {:>7} {:>12} {:>12} {:>12} {:>12} {:>12} {:>9}", "file", "KiB", "ph1 med ms", "ph1 p95 ms", "ph2 med ms",
      "ph2 p95 ms", "bat cpu med", "colored"
  );
  for (const auto& fixture : kFixtures) {
    for (const std::size_t kib : {1, 8, 64, 256}) {
      const auto bytes = repeated(fixture.piece, kib * 1024);
      const luciole::TextRequest request{.name = fixture.name, .contentType = fixture.contentType};
      std::vector<double> first;
      std::vector<double> second;
      std::vector<double> cpu;
      bool colored = false;
      for (std::size_t run = 0; run < runs; ++run) {
        const auto start = Clock::now();
        const auto document = luciole::textDocument(
            luciole::UserFileContent{.bytes = bytes, .truncated = false, .identity = {}}, request
        );
        const auto middle = Clock::now();
        const auto cpuBefore = childCpuMs();
        const auto result = luciole::highlighterColors(document, request, nullptr);
        const auto end = Clock::now();
        colored = result.has_value();
        first.push_back(std::chrono::duration<double, std::milli>(middle - start).count());
        if (document.unknownLanguage) {
          second.push_back(std::chrono::duration<double, std::milli>(end - middle).count());
          cpu.push_back(childCpuMs() - cpuBefore);
        }
      }
      const auto one = statsOf(first);
      if (second.empty()) {
        std::println(
            "{:<12} {:>7} {:>12.2f} {:>12.2f} {:>12} {:>12} {:>12} {:>9}", fixture.name, kib, one.median, one.p95, "-",
            "-", "-", "known"
        );
        continue;
      }
      const auto two = statsOf(second);
      std::println(
          "{:<12} {:>7} {:>12.2f} {:>12.2f} {:>12.2f} {:>12.2f} {:>12.2f} {:>9}", fixture.name, kib, one.median,
          one.p95, two.median, two.p95, statsOf(cpu).median, colored ? "yes" : "no"
      );
    }
  }
  std::error_code ignored;
  fs::remove_all(folder, ignored);
  return 0;
}
