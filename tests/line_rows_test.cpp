#include "editing/line_rows.h"
#include "test_check.h"

#include <algorithm>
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

  void hidesLines() {
    LineRows rows;
    rows.setHidden(
        {{.first = 3, .last = 5}, {.first = 8, .last = 8}, {.first = 4, .last = 6}, {.first = 0, .last = 0}}
    );
    TEST_CHECK(rows.hidesAny() && !rows.hidden(0) && !rows.hidden(2) && rows.hidden(3) && rows.hidden(6));
    TEST_CHECK(!rows.hidden(7) && rows.hidden(8) && !rows.hidden(9));
    TEST_CHECK(rows.shownAt(2) == 2 && rows.shownAt(6) == 2 && rows.shownAt(8) == 7);
    TEST_CHECK(rows.step(2, 1) == 7 && rows.step(7, 1) == 9 && rows.step(9, -2) == 2 && rows.step(1, -5) == 0);
    TEST_CHECK(rows.step(5, 1) == 7);
    TEST_CHECK(rows.top(2, 10) == 20 && rows.top(3, 10) == 30 && rows.top(7, 10) == 30 && rows.top(9, 10) == 40);
    TEST_CHECK(rows.lineAt(29, 10) == 2 && rows.lineAt(30, 10) == 7 && rows.lineAt(1000, 10) == 105);
    // Room under a hidden line is none.
    rows.setGaps({{.line = 2, .height = 5}, {.line = 4, .height = 50}});
    TEST_CHECK(rows.top(7, 10) == 35);
    rows.setHidden({});
    TEST_CHECK(!rows.hidesAny() && rows.top(7, 10) == 125);
  }

  // Against adding up line by line.
  void agreesWithCounting() {
    std::mt19937 random(7);
    for (int round = 0; round < 400; ++round) {
      std::vector<double> under(40);
      std::vector<char> hidden(40);
      std::vector<LineRows::Gap> gaps;
      std::vector<LineRows::Range> ranges;
      for (int i = 0; i < round % 12; ++i) {
        const auto line = static_cast<std::uint32_t>(random() % under.size());
        const double height = 1 + static_cast<double>(random() % 50);
        under[line] += height;
        gaps.push_back({.line = line, .height = height});
      }
      for (int i = 0; i < round % 5; ++i) {
        const auto first = static_cast<std::uint32_t>(1 + (random() % 30));
        const auto last = first + static_cast<std::uint32_t>(random() % 9);
        std::fill(hidden.begin() + first, hidden.begin() + last + 1, 1);
        ranges.push_back({.first = first, .last = last});
      }
      LineRows rows;
      rows.setGaps(gaps);
      rows.setHidden(ranges);
      double top = 0;
      std::uint32_t before = 0;
      for (std::uint32_t line = 0; line < under.size(); ++line) {
        TEST_CHECK(rows.top(line, 10) == top && rows.hidden(line) == (hidden[line] != 0));
        if (hidden[line] != 0) {
          TEST_CHECK(rows.shownAt(line) == before);
          continue;
        }
        TEST_CHECK(rows.lineAt(top, 10) == line && rows.lineAt(top + 9 + under[line], 10) == line);
        TEST_CHECK(line == 0 || (rows.step(before, 1) == line && rows.step(line, -1) == before));
        top += 10 + under[line];
        before = line;
      }
    }
  }
} // namespace

int main() {
  standsWithoutGaps();
  leavesRoomUnderLines();
  leavesOutHeightsThatAreNone();
  hidesLines();
  agreesWithCounting();
  return 0;
}
