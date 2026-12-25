#pragma once

#include "engine_editor_rig.h"
#include "temp_folder.h"

#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <sys/stat.h>
#include <vector>

// Editors that break their lines, over a real engine whose requests are written down.
namespace luciole::test::engine {
  // Puts itself between the editor and the engine that INCANT_ENGINE or the search gives, and copies what is asked.
  class Listener {
  public:
    Listener() : m_folder("luciole-wrap-") {
      const auto script = m_folder.path() / "engine";
      m_log = m_folder.path() / "asked";
      std::ofstream(script) << std::format(
          "#!/bin/sh\ntee -a '{}' | '{}'\n", m_log.string(), program().value().string()
      );
      ::chmod(script.c_str(), 0700);
      ::setenv("INCANT_ENGINE", script.c_str(), 1);
    }

    // How often each operation was asked since the last call, once no more comes.
    std::map<int, int> asked() {
      std::string all;
      std::size_t size = 1;
      // The copy may be a moment behind the engine.
      while (std::exchange(size, all.size()) != all.size() || all.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::ifstream in(m_log, std::ios::binary);
        all.assign(std::istreambuf_iterator<char>(in), {});
        if (all.empty()) {
          break;
        }
      }
      std::map<int, int> out;
      while (m_read + 9 <= all.size()) {
        std::uint32_t length = 0;
        for (std::size_t i = 4; i > 0; --i) {
          length = (length << 8U) | static_cast<unsigned char>(all[m_read + i - 1]);
        }
        ++out[static_cast<unsigned char>(all[m_read + 8])];
        m_read += length + 4;
      }
      return out;
    }

  private:
    TempFolder m_folder;
    std::filesystem::path m_log;
    std::size_t m_read = 0;
  };

  struct WrapRig : Rig {
    WrapRig(::test::SceneCapture& rig, std::string_view content, std::string_view name = "notes.txt")
        : Rig(rig, content, name) {
      view->setWrapped(true);
    }

    const incant::Rows& rows() const { return text->rows(); }

    // The rows a position is in and the one at the top of the view, by their numbers.
    const incant::Row& rowOf(std::uint32_t position) const {
      const auto after = std::ranges::upper_bound(rows().rows, position, {}, &incant::Row::position);
      TEST_CHECK(after != rows().rows.begin());
      return *std::prev(after);
    }
    std::uint32_t numberOf(const incant::Row& row) const {
      return rows().firstRow + static_cast<std::uint32_t>(&row - rows().rows.data());
    }
    // Where a character stands.
    std::optional<LayoutRect> cellAt(std::uint32_t position) const {
      const auto& row = rowOf(position);
      // The line's start, as far as it is among the rows; else from the caret.
      const auto first = std::ranges::lower_bound(rows().rows, row.line, {}, &incant::Row::line);
      if (!first->goneOn) {
        return view->cellRect(row.line, position - first->position);
      }
      return row.line == rows().caretLine
          ? view->cellRect(row.line, position - (rows().caretPosition - rows().caretColumn))
          : std::nullopt;
    }
    void clickOn(std::uint32_t position) {
      settle();
      const auto cell = cellAt(position);
      TEST_CHECK(cell.has_value());
      click(cell->x + (cell->width * 0.3F), cell->y + (cell->height / 2));
    }
    std::uint32_t head() { return selections().front().head; }
    // The position that starts the row at the top, or the one with the room there under it.
    std::uint32_t top() {
      settle();
      std::optional<std::uint32_t> found;
      for (const auto& row : rows().rows) {
        const auto cell = cellAt(row.position);
        if (cell && (!found || cell->y <= 0)) {
          found = row.position;
        }
      }
      TEST_CHECK(found.has_value());
      return *found;
    }
  };

  inline std::string prose(std::size_t size, unsigned seed = 1) {
    constexpr std::array<std::string_view, 12> kWords{"a",       "river", "through", "the",       "quiet", "town",
                                                      "carried", "light", "and",     "somewhere", "bells", "answered"};
    std::string out;
    // A plain sequence, so that a test reads the same each time.
    auto state = seed;
    std::size_t line = 0;
    while (out.size() < size) {
      state = (state * 1103515245U) + 12345U;
      out += kWords.at((state >> 16U) % kWords.size());
      line += 1;
      const bool ends = line > 8 + ((state >> 8U) % 60);
      out += ends ? ".\n" : " ";
      line = ends ? 0 : line;
    }
    return out;
  }
} // namespace luciole::test::engine
