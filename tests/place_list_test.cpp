#include "desktop_palette_fixtures.h"
#include "scene_capture.h"
#include "test_check.h"
#include "ui/color_mix.h"
#include "ui/controls/box.h"
#include "ui/controls/label.h"
#include "ui/controls/place_list.h"
#include "ui/palette.h"
#include "ui/palette_file.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <print>
#include <string>
#include <utility>
#include <vector>

// How the list draws: a heading that is a file's path stands apart from the lines under it, and a list without
// headings is as it was.
namespace {
  using luciole::PlaceList;
  using Item = PlaceList::Item;

  constexpr float kTop = 30; // of the first row
  constexpr float kRow = 24;
  constexpr ColorRole kBand = ColorRole::Surface;

  struct Drawn {
    std::vector<const Label*> labels; // from left to right
    const Box* back = nullptr;        // when one is shown
  };

  Drawn drawn(const PlaceList& list, std::size_t row) {
    Drawn out;
    const float top = kTop + (static_cast<float>(row) * kRow);
    const auto in = [&](const Node& node) {
      const float middle = node.y() + (node.height() / 2);
      return node.visible() && middle >= top && middle < top + kRow && node.height() <= kRow;
    };
    for (const auto& child : list.children()) {
      if (const auto* label = dynamic_cast<const Label*>(child.get())) {
        if (in(*label) && !label->text().empty()) {
          out.labels.push_back(label);
        }
      } else if (const auto* box = dynamic_cast<const Box*>(child.get()); box != nullptr && in(*box)) {
        out.back = box;
      }
    }
    std::ranges::sort(out.labels, {}, [](const Label* label) { return label->x(); });
    return out;
  }

  std::vector<std::string> texts(const Drawn& row) {
    std::vector<std::string> out;
    for (const auto* label : row.labels) {
      out.push_back(label->text());
    }
    return out;
  }

  float right(const Label& label) { return label.x() + label.width(); }

  void show(::test::SceneCapture& capture, PlaceList& list, float width) {
    const auto size = list.sizeWithin(width, 1000);
    list.setSize(size.width, size.height);
    TEST_CHECK(!capture.capture(list, static_cast<int>(size.width), static_cast<int>(size.height), 1).rgba.empty());
  }

  Item heading(std::string text, PlaceList::Check check = PlaceList::Check::None) {
    return {.where = {}, .text = std::move(text), .heading = true, .check = check, .path = true};
  }

  Item line(std::string where, std::string text) { return {.where = std::move(where), .text = std::move(text)}; }

  void drawsAHeading(::test::SceneCapture& capture) {
    PlaceList list(
        "Found",
        {heading("src/a/lib.rs"),
         line("7", "    a total"),
         line("125", "\t \tb total  "),
         heading("top.rs"),
         line("3", "c"),
         {.where = {}, .text = "Changed and/or kept", .heading = true},
         line("4", "d")}
    );
    list.select(4);
    show(capture, list, 420);

    const auto first = drawn(list, 0);
    TEST_CHECK(texts(first) == (std::vector<std::string>{"lib.rs", "src/a"}));
    const auto& name = *first.labels[0];
    const auto& folder = *first.labels[1];
    TEST_CHECK(name.font().weight == FontWeight::Bold && name.font().family.empty());
    TEST_CHECK(name.color() == colorForRole(ColorRole::OnSurface));
    TEST_CHECK(folder.font().weight == FontWeight::Normal && folder.font().family.empty());
    TEST_CHECK(folder.color() == colorForRole(ColorRole::OnSurfaceVariant));
    TEST_CHECK(folder.fontSize() < name.fontSize() && folder.x() > right(name));
    // One baseline.
    TEST_CHECK(std::abs((name.y() + name.baselineOffset()) - (folder.y() + folder.baselineOffset())) <= 1);
    TEST_CHECK(first.back != nullptr && first.back->style().fill == colorForRole(kBand));
    TEST_CHECK(first.back->x() == 6 && first.back->width() == list.width() - 12 && first.back->height() == kRow);
    TEST_CHECK(first.back->style().radius.tl == 8);
    TEST_CHECK(texts(drawn(list, 3)) == std::vector<std::string>{"top.rs"} && drawn(list, 3).back != nullptr);
    // A heading that is no path is whole.
    TEST_CHECK(texts(drawn(list, 5)) == std::vector<std::string>{"Changed and/or kept"});
    TEST_CHECK(drawn(list, 5).back != nullptr);

    const auto seven = drawn(list, 1);
    const auto more = drawn(list, 2);
    TEST_CHECK(texts(seven) == (std::vector<std::string>{"7", "a total"}) && seven.back == nullptr);
    TEST_CHECK(texts(more) == (std::vector<std::string>{"125", "b total  "}) && more.back == nullptr);
    TEST_CHECK(std::abs(right(*seven.labels[0]) - right(*more.labels[0])) <= 0.5F);
    TEST_CHECK(seven.labels[0]->x() > more.labels[0]->x());
    TEST_CHECK(seven.labels[1]->x() == more.labels[1]->x() && seven.labels[1]->font().family == "monospace");
    TEST_CHECK(more.labels[0]->x() > name.x()); // under the heading
    // What the owner and the filter compare is as it was.
    TEST_CHECK(list.item(0).text == "src/a/lib.rs" && list.item(1).text == "    a total");

    const auto chosen = drawn(list, 4);
    TEST_CHECK(chosen.back != nullptr && chosen.back->style().fill == colorForRole(ColorRole::PrimaryContainer));
    TEST_CHECK(chosen.back->style().radius.tl == 4);
  }

  void marksAHeading(::test::SceneCapture& capture) {
    using enum PlaceList::Check;
    PlaceList list("Chosen", {heading("src/lib.rs", On), {.where = "1", .text = "  x", .check = On}});
    list.select(0);
    show(capture, list, 420);
    const auto on = luciole::markedColors();
    const auto row = drawn(list, 0);
    TEST_CHECK(texts(row) == (std::vector<std::string>{"lib.rs", "src"}));
    TEST_CHECK(row.labels[0]->color() == on.text && row.labels[1]->color() == on.quiet);
    TEST_CHECK(row.back != nullptr && row.back->style().fill == colorForRole(ColorRole::PrimaryContainer));
    TEST_CHECK(row.back->style().radius.tl == 8);
    list.select(1);
    show(capture, list, 420);
    const auto rest = drawn(list, 0);
    TEST_CHECK(rest.labels[0]->color() == colorForRole(ColorRole::OnSurface));
    TEST_CHECK(rest.back != nullptr && rest.back->style().fill == colorForRole(kBand));
  }

  void cutsTheFolderFirst(::test::SceneCapture& capture) {
    PlaceList list("Found", {heading("crates/parser/src/llvm_codegen/llvm/binding_kind.rs"), line("1", "x")});
    show(capture, list, 420);
    const float name = drawn(list, 0).labels.at(0)->width();
    const float folder = drawn(list, 0).labels.at(1)->width();
    TEST_CHECK(drawn(list, 0).labels[1]->ellipsize() == TextEllipsize::Start);
    show(capture, list, 220);
    auto row = drawn(list, 0);
    TEST_CHECK(row.labels.at(0)->text() == "binding_kind.rs" && row.labels[0]->width() == name);
    TEST_CHECK(row.labels.size() == 2 && row.labels[1]->width() < folder && right(*row.labels[1]) <= 220 - 12);
    // With no room for a folder there is none, and the name is still whole.
    show(capture, list, name + 30);
    row = drawn(list, 0);
    TEST_CHECK(texts(row) == std::vector<std::string>{"binding_kind.rs"} && row.labels[0]->width() == name);
    show(capture, list, 420);
    TEST_CHECK(drawn(list, 0).labels.size() == 2);
  }

  // Rows are used again for other items as the list scrolls: a heading's row for a line and the other way around.
  void redrawsItsRows(::test::SceneCapture& capture) {
    std::vector<Item> items;
    for (int i = 0; i < 12; ++i) {
      items.push_back(heading(std::format("dir/f{}.rs", i)));
      items.push_back(line("1", "  one"));
      items.push_back(line("2", "two"));
    }
    PlaceList list("Found", std::move(items));
    const auto check = [&](std::size_t first) {
      TEST_CHECK(list.first() == first);
      const float text = drawn(list, first == 0 ? 1 : 0).labels.at(1)->x();
      TEST_CHECK(text > 12 + 12);
      for (std::size_t row = 0; row < PlaceList::kMostRows; ++row) {
        const auto at = first + row;
        const auto shown = drawn(list, row);
        const bool named = at % 3 == 0;
        TEST_CHECK(shown.labels.size() == 2);
        const auto& main = *shown.labels[named ? 0 : 1];
        TEST_CHECK(main.text() == (named ? std::format("f{}.rs", at / 3) : at % 3 == 1 ? "one" : "two"));
        TEST_CHECK(main.font().weight == (named ? FontWeight::Bold : FontWeight::Normal));
        TEST_CHECK(main.font().family == (named ? "" : "monospace"));
        TEST_CHECK(main.x() == (named ? 12 : text));
        if (at == list.selected()) {
          TEST_CHECK(shown.back != nullptr);
          TEST_CHECK(shown.back->style().fill == colorForRole(ColorRole::PrimaryContainer));
        } else if (named) {
          TEST_CHECK(shown.back != nullptr && shown.back->style().fill == colorForRole(kBand));
          TEST_CHECK(shown.back->style().radius.tl == 8);
        } else {
          TEST_CHECK(shown.back == nullptr);
        }
      }
    };
    show(capture, list, 420);
    check(0);
    list.select(35);
    show(capture, list, 420);
    check(26); // row 0 goes from a heading to a line, row 1 the other way
  }

  void leavesAListWithoutHeadings(::test::SceneCapture& capture) {
    PlaceList list("Declarations", {line("2", "mod a/b {"), line("125", "  fn c()")});
    list.select(0);
    show(capture, list, 420);
    TEST_CHECK(list.children().size() == 3 + (3 * 2)); // the background, the title, the rows and the area
    const auto first = drawn(list, 0);
    const auto second = drawn(list, 1);
    TEST_CHECK(texts(first) == (std::vector<std::string>{"2", "mod a/b {"}));
    TEST_CHECK(texts(second) == (std::vector<std::string>{"125", "  fn c()"}));
    TEST_CHECK(first.labels[0]->x() == 12 && second.labels[0]->x() == 12);
    TEST_CHECK(first.labels[1]->x() == second.labels[1]->x() && second.back == nullptr);
  }

  // The band stands apart from the list, and both of a heading's colors read on it.
  void readsInEveryPalette() {
    std::vector<std::pair<std::string, Palette>> all{
        {"built in, dark", luciole::defaultPalette(luciole::ColorScheme::Dark)},
        {"built in, light", luciole::defaultPalette(luciole::ColorScheme::Light)},
    };
    for (const auto& theme : desktop_palette_fixtures::fixtures()) {
      all.emplace_back(theme.name, theme.palette);
    }
    const Palette before = palette;
    bool reads = true;
    for (const auto& [name, colors] : all) {
      setPalette(colors);
      const auto list = colors.surfaceContainerHigh;
      for (const auto role : {ColorRole::Surface, ColorRole::SurfaceContainerHighest, ColorRole::SurfaceContainerLow}) {
        const auto band = colorForRole(role);
        std::println(
            "{} {}: apart {:.2f} {:.3f}, name {:.1f}, folder {:.1f}", name, colorRoleToken(role),
            luciole::contrastRatio(band, list), luciole::oklabDistance(band, list),
            luciole::contrastRatio(colors.onSurface, band), luciole::contrastRatio(colors.onSurfaceVariant, band)
        );
      }
      const auto band = colorForRole(kBand);
      reads = reads
          && luciole::oklabDistance(band, list) >= 0.03F
          && luciole::contrastRatio(colors.onSurface, band) >= 4.5F
          && luciole::contrastRatio(colors.onSurfaceVariant, band) >= 3.0F;
    }
    setPalette(before);
    TEST_CHECK(reads);
  }
} // namespace

int main() {
  readsInEveryPalette();
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::defaultPalette(luciole::ColorScheme::Dark));
  leavesAListWithoutHeadings(*capture);
  drawsAHeading(*capture);
  marksAHeading(*capture);
  cutsTheFolderFirst(*capture);
  redrawsItsRows(*capture);
  std::println("place list checks passed");
  return 0;
}
