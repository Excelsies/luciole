#include "editing/line_rows.h"
#include "test_check.h"

#include <cmath>
#include <limits>
#include <random>
#include <vector>

using luciole::editing::LineRows;

namespace {
  void standsWithoutGaps() {
    const LineRows rows;
    TEST_CHECK(rows.top(0, 10) == 0 && rows.top(7, 10) == 70);
    TEST_CHECK(rows.lineAt(-5, 10) == 0 && rows.lineAt(9.9, 10) == 0 && rows.lineAt(10, 10) == 1);
    TEST_CHECK(rows.lineAt(std::nan(""), 10) == 0 && rows.lineAt(50, 0) == 0);
  }

  void leavesRoomUnderLines() {
    LineRows rows;
    rows.setGaps({{.line = 5, .height = 30}, {.line = 2, .height = 15}, {.line = 5, .height = 1}});
    TEST_CHECK(rows.top(2, 10) == 20 && rows.top(3, 10) == 45 && rows.top(5, 10) == 65 && rows.top(6, 10) == 106);
    TEST_CHECK(rows.lineAt(29, 10) == 2 && rows.lineAt(44, 10) == 2 && rows.lineAt(45, 10) == 3);
    TEST_CHECK(rows.lineAt(105, 10) == 5 && rows.lineAt(106, 10) == 6 && rows.lineAt(200, 10) == 15);
    rows.setGaps({});
    TEST_CHECK(rows.top(6, 10) == 60);
  }

  void leavesOutHeightsThatAreNone() {
    LineRows rows;
    rows.setGaps(
        {{.line = 0, .height = -4},
         {.line = 1, .height = std::numeric_limits<double>::infinity()},
         {.line = 2, .height = std::nan("")},
         {.line = 3, .height = 0}}
    );
    TEST_CHECK(rows.top(9, 10) == 90);
  }

  // Against adding up line by line.
  void agreesWithCounting() {
    std::mt19937 random(7);
    for (int round = 0; round < 200; ++round) {
      std::vector<double> under(40);
      std::vector<LineRows::Gap> gaps;
      for (int i = 0; i < round % 12; ++i) {
        const auto line = static_cast<std::uint32_t>(random() % under.size());
        const double height = 1 + static_cast<double>(random() % 50);
        under[line] += height;
        gaps.push_back({.line = line, .height = height});
      }
      LineRows rows;
      rows.setGaps(gaps);
      double top = 0;
      for (std::uint32_t line = 0; line < under.size(); ++line) {
        TEST_CHECK(rows.top(line, 10) == top);
        TEST_CHECK(rows.lineAt(top, 10) == line && rows.lineAt(top + 9 + under[line], 10) == line);
        top += 10 + under[line];
      }
    }
  }
} // namespace

int main() {
  standsWithoutGaps();
  leavesRoomUnderLines();
  leavesOutHeightsThatAreNone();
  agreesWithCounting();
  return 0;
}
