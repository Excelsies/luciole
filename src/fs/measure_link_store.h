#pragma once

#include "fs/hard_links.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Where a measure walk keeps the names of hard-linked files until the walk ends, one store per thread.
namespace luciole::measure_walk {
  // Every chunk is mapped on its own, so freeing one gives its memory back to the system at once.
  inline constexpr std::size_t kChunkBytes = 128U * 1024U;
  // Elements and text are addressed by 32-bit numbers: a store stops growing before they would wrap.
  inline constexpr std::size_t kMostStored = 0xFFFF0000U;

  inline constexpr std::uint32_t kNoDirect = 0xFFFFFFFFU;
  inline constexpr std::uint32_t kRecordLimit = 1U << 30; // record numbers of a walk are below this

  // The number the names of the next worker start at, when `count` names follow `base`: names of all workers are
  // numbered in 32 bits, with kNoDirect meaning none. Throws std::length_error when they would not fit.
  inline std::uint32_t nextDirectBase(std::uint32_t base, std::size_t count) {
    if (count > kNoDirect - base) {
      throw std::length_error("too many names of hard-linked files");
    }
    return base + static_cast<std::uint32_t>(count);
  }

  void* mapChunk(); // throws std::bad_alloc
  void unmapChunk(void* chunk) noexcept;

  // Elements of a trivial type in chunks of kChunkBytes. An element never moves once stored. A run of elements is
  // never split across two chunks, so the tail of a chunk can be left unused.
  template <class T> class Chunks {
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);

  public:
    static constexpr std::size_t kPerChunk = kChunkBytes / sizeof(T);

    Chunks() = default;
    Chunks(const Chunks&) = delete;
    Chunks& operator=(const Chunks&) = delete;
    Chunks(Chunks&& other) noexcept : m_chunks(std::move(other.m_chunks)), m_end(std::exchange(other.m_end, 0)) {
      other.m_chunks.clear();
    }
    Chunks& operator=(Chunks&& other) noexcept {
      if (this != &other) {
        clear();
        m_chunks = std::move(other.m_chunks);
        m_end = std::exchange(other.m_end, 0);
        other.m_chunks.clear();
      }
      return *this;
    }
    ~Chunks() { clear(); }

    // One past the last index in use.
    std::size_t end() const { return m_end; }
    std::size_t chunkCount() const { return m_chunks.size(); }

    // Room for `count` elements side by side; returns the index of the first. Throws when `count` does not fit one
    // chunk or the store would pass kMostStored.
    std::size_t reserve(std::size_t count) {
      if (count == 0 || count > kPerChunk) {
        throw std::length_error("a run does not fit a chunk");
      }
      std::size_t at = m_end;
      if (const auto used = at % kPerChunk; used != 0 && used + count > kPerChunk) {
        at += kPerChunk - used;
      }
      if (at + count > kMostStored) {
        throw std::length_error("too many stored elements");
      }
      const std::size_t last = (at + count - 1) / kPerChunk;
      while (m_chunks.size() <= last) {
        m_chunks.push_back(static_cast<T*>(mapChunk()));
      }
      m_end = at + count;
      return at;
    }

    std::size_t push(const T& value) {
      const auto at = reserve(1);
      at_(at) = value;
      return at;
    }

    T& at(std::size_t index) { return at_(index); }
    const T& at(std::size_t index) const { return m_chunks[index / kPerChunk][index % kPerChunk]; }

    // The elements of chunk `c`, up to the end of the store; for a store filled one element at a time.
    const T* chunkBegin(std::size_t c) const { return m_chunks[c]; }
    std::size_t chunkSize(std::size_t c) const { return std::min(kPerChunk, m_end - (c * kPerChunk)); }

    // Gives chunk `c` back; the store must not be read there again.
    void release(std::size_t c) noexcept {
      if (m_chunks[c] != nullptr) {
        unmapChunk(m_chunks[c]);
        m_chunks[c] = nullptr;
      }
    }

    void clear() noexcept {
      for (auto*& chunk : m_chunks) {
        if (chunk != nullptr) {
          unmapChunk(chunk);
          chunk = nullptr;
        }
      }
      m_chunks.clear();
      m_end = 0;
    }

  private:
    T& at_(std::size_t index) { return m_chunks[index / kPerChunk][index % kPerChunk]; }

    std::vector<T*> m_chunks;
    std::size_t m_end = 0;
  };

  // One name of a file with several names. Which name owns the file is settled when the walk ends.
  struct LinkName {
    std::uint64_t inode = 0; // a walk never leaves its device, so the inode identifies the file
    std::uint64_t apparentBytes = 0;
    std::uint64_t allocatedBytes = 0;
    // Record numbers stay below kRecordLimit, so the kind of name shares their word.
    std::uint32_t record : 30 = 0;
    std::uint32_t kind : 2 = 0;       // a LinkKind
    std::uint32_t direct = kNoDirect; // index of its DirectName when the name is in its record's own folder

    LinkKind linkKind() const { return static_cast<LinkKind>(kind); }
  };
  static_assert(sizeof(LinkName) == 32);

  // What a name in a record's own folder keeps beyond a LinkName: its file-list entry.
  struct DirectName {
    std::int64_t modified = 0;
    std::uint32_t textAt = 0;
    std::uint32_t length = 0;
    bool symlink = false;
  };

  struct LinkStore {
    Chunks<LinkName> names;
    Chunks<DirectName> directs;
    Chunks<char> text;

    // A name below its record's own folder.
    void add(const LinkName& name) { names.push(name); }
    // A name in its record's own folder, kept with its text.
    void addDirect(LinkName name, std::string_view value, std::int64_t modified, bool symlink);
    std::string_view textOf(const DirectName& direct) const;
  };
} // namespace luciole::measure_walk
