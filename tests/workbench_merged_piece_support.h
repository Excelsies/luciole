#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <print>
#include <random>
#include <string>
#include <vector>

// What the tests of the merged "more" piece share: the failure tally, the count of inputs that reached the lone
// case, and the shapes of weights.
namespace luciole::test::merged {
  // Each section reports its first failure, so one run shows which pictures merge one entry.
  struct Tally {
    int failures = 0;
    bool said = false;
    int reached = 0; // inputs of the section that reached the lone case
  };
  inline Tally tally;

  inline void section() {
    tally.said = false;
    tally.reached = 0;
  }

  inline void require(bool ok, const std::string& what) {
    if (ok) {
      return;
    }
    ++tally.failures;
    if (!tally.said) {
      tally.said = true;
      std::println(stderr, "merged piece of one entry: {}", what);
    }
  }

  inline void reachedLone(bool lone) { tally.reached += lone ? 1 : 0; }

  inline void endSection(const std::string& name) {
    require(tally.reached > 0, name + ": no input reached the lone case");
  }

  // Weights, heaviest first, that sum to 1: shapes 0-4 fall by a ratio, 5 has a heavy first entry, the others are
  // drawn from a fixed generator.
  inline std::vector<double> shapeOf(std::size_t count, int shape) {
    static constexpr double kRatios[] = {0.5, 0.7, 0.85, 0.95, 1.0};
    std::mt19937 generator(static_cast<unsigned>(count * 100 + static_cast<std::size_t>(shape)));
    std::uniform_real_distribution<double> unit(0.01, 1.0);
    std::vector<double> weights;
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
      double w = 0;
      if (shape < 5) {
        w = std::pow(kRatios[shape], static_cast<double>(i));
      } else if (shape == 5) {
        w = i == 0 ? 20.0 : 1.0;
      } else {
        w = std::pow(unit(generator), 3);
      }
      weights.push_back(w);
      sum += w;
    }
    std::ranges::sort(weights, std::greater{});
    for (auto& w : weights) {
      w /= sum;
    }
    return weights;
  }

  inline constexpr int kShapes = 40;

  inline double sumOf(const std::vector<double>& values) {
    double sum = 0;
    for (const double value : values) {
      sum += value;
    }
    return sum;
  }

} // namespace luciole::test::merged
