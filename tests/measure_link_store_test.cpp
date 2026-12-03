#include "fs/measure_link_store.h"
#include "test_check.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

// The store a measure walk keeps linked names in: elements stay where they were put across chunk ends, and the 32-bit
// numbers of the names of all workers never wrap.
namespace {
  using namespace luciole::measure_walk;

  void elementsKeepTheirPlaceAcrossChunks() {
    Chunks<std::uint64_t> store;
    const auto count = (Chunks<std::uint64_t>::kPerChunk * 3) + 5;
    for (std::size_t i = 0; i < count; ++i) {
      TEST_CHECK(store.push(i * 7) == i);
    }
    TEST_CHECK(store.end() == count && store.chunkCount() == 4);
    for (std::size_t i = 0; i < count; i += 997) {
      TEST_CHECK(store.at(i) == i * 7);
    }
    TEST_CHECK(store.chunkSize(0) == Chunks<std::uint64_t>::kPerChunk && store.chunkSize(3) == 5);
  }

  bool refused(std::uint32_t base, std::size_t count) {
    try {
      static_cast<void>(nextDirectBase(base, count));
    } catch (const std::length_error&) {
      return true;
    }
    return false;
  }

  void numbersOfNamesStayInThirtyTwoBits() {
    TEST_CHECK(nextDirectBase(0, 10) == 10 && nextDirectBase(10, 5) == 15);
    // The numbers are base .. base + count - 1, and the largest value of 32 bits means no name.
    TEST_CHECK(nextDirectBase(kNoDirect - 3, 3) == kNoDirect);
    TEST_CHECK(refused(kNoDirect - 3, 4));
    // Two workers that each hold the most a store takes would wrap.
    TEST_CHECK(!refused(0, kMostStored) && refused(static_cast<std::uint32_t>(kMostStored), kMostStored));
  }

  // What a process writes to stderr while `run` runs, read from a temporary file.
  template <class F> std::string stderrOf(F run) {
    auto path = (std::filesystem::temp_directory_path() / "luciole-link-store-XXXXXX").string();
    const int file = ::mkstemp(path.data());
    TEST_CHECK(file >= 0);
    const int saved = ::dup(STDERR_FILENO);
    TEST_CHECK(saved >= 0);
    TEST_CHECK(::dup2(file, STDERR_FILENO) >= 0);
    run();
    TEST_CHECK(::dup2(saved, STDERR_FILENO) >= 0);
    ::close(saved);
    ::close(file);
    std::ifstream in(path);
    std::ostringstream text;
    text << in.rdbuf();
    std::filesystem::remove(path);
    return text.str();
  }

  // A refused unmap keeps the mapping and says so once, however often it happens: an address that is not a page start
  // is refused with EINVAL.
  void refusedUnmapDoesNotStopTheProgram() {
    char* chunk = static_cast<char*>(mapChunk());
    const auto text = stderrOf([&] {
      unmapChunk(chunk + 1);
      unmapChunk(chunk + 1);
    });
    TEST_CHECK(text.find("munmap") != std::string::npos);
    TEST_CHECK(text.find("munmap") == text.rfind("munmap")); // once
    chunk[0] = 'x';                                          // the mapping is still there
    unmapChunk(chunk);
  }
} // namespace

int main() {
  refusedUnmapDoesNotStopTheProgram();
  elementsKeepTheirPlaceAcrossChunks();
  numbersOfNamesStayInThirtyTwoBits();
  return 0;
}
