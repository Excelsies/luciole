#pragma once

#include "fs/subtree_measure_walk.h"
#include "test_check.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>

// What the tests of a walk the limit ended share: files made on disk and the child record of a table's root.
namespace luciole::test::held {
  namespace fs = std::filesystem;

  inline void put(const fs::path& path, std::size_t bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << std::string(bytes, 'x');
    TEST_CHECK(out.good());
  }

  inline const MeasureRecord* child(const MeasureTable& table, const std::string& name) {
    const auto& root = table.records[0];
    for (auto c = root.firstChild; c < root.firstChild + root.childCount; ++c) {
      if (table.records[c].name == name) {
        return &table.records[c];
      }
    }
    return nullptr;
  }
} // namespace luciole::test::held
