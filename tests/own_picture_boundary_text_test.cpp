#include "own_picture_text_files.h"

#include <array>
#include <limits>

// Every reader of a format with a text header against the boundary table, and the FITS files whose scaling cards and
// samples are at the edges of a double.
namespace {
  using namespace luciole::test::own;
  using namespace luciole::test::own::table;

  void fitsRealEdges(Report& report) {
    constexpr double kBig = 1e308;
    const std::array<std::string_view, 7> cards{"1.0", "0.0", "1E308", "-1E308", "1E-308", "1D400", "+1.5"};
    for (const auto scale : cards) {
      for (const auto zero : cards) {
        run(report, std::format("fits BSCALE={} BZERO={}", scale, zero), fitsDoubles(scale, zero, {-kBig, kBig, 0, 1}),
            "image/fits");
      }
    }
    run(report, "fits samples of -1e308 and 1e308", fitsDoubles("1.0", "0.0", {-kBig, kBig, -kBig, kBig}),
        "image/fits");
    run(report, "fits samples of infinity and NaN",
        fitsDoubles("1.0", "0.0", {std::numeric_limits<double>::infinity(), std::nan(""), 1, 2}), "image/fits");
  }
} // namespace

int main() {
  Report report;
  fitsRealEdges(report);
  for (const auto& file : {pam(), pfm(), xbm(), fits()}) {
    runText(report, file);
  }
  return finish(report, "own-picture-boundary-text");
}
