#include "formats/styled_text.h"
#include "imaging/text_tile_service.h"
#include "test_check.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <glib.h>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <thread>
#include <vector>

// Selection queries to the tile service: answered in turn with the tiles, the newest first, from the layout of the
// latest revision, with the answers of the layout itself.
namespace {
  using namespace luciole;
  using Clock = std::chrono::steady_clock;

  std::shared_ptr<const formats::StyledDocument> lines(int count) {
    std::string text;
    for (int i = 0; i < count; ++i) {
      text += std::format(".rule{} {{ color: #{:02x}{:02x}80; }} /* line {} */\n", i, (i * 7) % 256, (i * 13) % 256, i);
    }
    return std::make_shared<const formats::StyledDocument>(formats::styledText(text, formats::fileKind("a.css")));
  }

  TextTileOptions options() {
    TextTileOptions out{.width = 400.0, .scale = 1.0, .theme = {}, .fonts = {}};
    out.theme.roles.fill(rgbHex(0xE0E0E0));
    out.theme.background = rgbHex(0x101010);
    return out;
  }

  struct Events {
    std::vector<char> order; // 'L' layout, 'T' tile, 'S' selection answer, in the order they arrived
    std::vector<TextSelectionAnswer> answers;
    std::vector<std::uint64_t> answerRevisions;
    std::optional<TextTileGeometry> geometry;
    std::size_t tiles = 0;
  };

  TextTileEvents recorder(Events& into) {
    return {
        .laidOut =
            [&into](std::uint64_t, std::expected<TextTileGeometry, std::string> geometry) {
              TEST_CHECK(geometry.has_value());
              into.geometry = *geometry;
              into.order.push_back('L');
            },
        .tile =
            [&into](std::uint64_t, std::size_t, std::expected<TextTile, std::string> tile) {
              TEST_CHECK(tile.has_value());
              ++into.tiles;
              into.order.push_back('T');
            },
        .selected =
            [&into](std::uint64_t revision, TextSelectionAnswer answer) {
              into.answerRevisions.push_back(revision);
              into.answers.push_back(std::move(answer));
              into.order.push_back('S');
            },
    };
  }

  void pumpUntil(auto done) {
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (!done()) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TEST_CHECK(Clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  std::vector<std::size_t> firstTiles(std::size_t count) {
    std::vector<std::size_t> out(count);
    for (std::size_t i = 0; i < count; ++i) {
      out[i] = i;
    }
    return out;
  }

  void theAnswerIsTheLayoutsOwn() {
    TextTileService service;
    Events events;
    const auto doc = lines(300);
    auto handle = service.open(doc, options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    TextTileLayout own(doc, options());
    const TextPosition from{.block = 0, .line = 3, .column = 2};
    const TextPosition to{.block = 0, .line = 5, .column = 4};
    const auto top = 0;
    const auto bottom = 400;
    const auto box = own.characterBox(from);
    TEST_CHECK(box.has_value());
    handle.select(
        {.point = std::pair{box->x + 1.0, box->y + 2.0}, .range = std::pair{from, to}, .top = top, .bottom = bottom}
    );
    pumpUntil([&] { return !events.answers.empty(); });
    TEST_CHECK(events.answers.size() == 1);
    TEST_CHECK(events.answers[0].located == own.positionAt(box->x + 1.0, box->y + 2.0));
    const auto expected = own.selectionBoxes(from, to, top, bottom);
    TEST_CHECK(events.answers[0].boxes.size() == expected.size() && !expected.empty());
    for (std::size_t i = 0; i < expected.size(); ++i) {
      TEST_NEAR(events.answers[0].boxes[i].x, expected[i].x, 0.01);
      TEST_NEAR(events.answers[0].boxes[i].width, expected[i].width, 0.01);
    }
    // The caret's box is the layout's own character box; a position the document does not hold has none.
    handle.select(
        {.point = std::nullopt,
         .range = std::nullopt,
         .top = 0,
         .bottom = 100,
         .caret = TextPosition{.block = 0, .line = 4, .column = 3}}
    );
    pumpUntil([&] { return events.answers.size() == 2; });
    const auto caret = own.characterBox({.block = 0, .line = 4, .column = 3});
    TEST_CHECK(caret.has_value() && events.answers[1].caretBox.has_value());
    TEST_NEAR(events.answers[1].caretBox->x, caret->x, 0.01);
    TEST_NEAR(events.answers[1].caretBox->y, caret->y, 0.01);
    handle.select(
        {.point = std::nullopt,
         .range = std::nullopt,
         .top = 0,
         .bottom = 100,
         .caret = TextPosition{.block = 9, .line = 0, .column = 0}}
    );
    pumpUntil([&] { return events.answers.size() == 3; });
    TEST_CHECK(!events.answers[2].caretBox.has_value());
    // A query with nothing in it still answers, so the view knows the selection is gone.
    handle.select({.point = std::nullopt, .range = std::nullopt, .top = 0, .bottom = 100});
    pumpUntil([&] { return events.answers.size() == 4; });
    TEST_CHECK(!events.answers[3].located && events.answers[3].boxes.empty() && !events.answers[3].caretBox);
  }

  void aQueryBehindTilesIsAnsweredFirst() {
    TextTileService service;
    Events events;
    const auto doc = lines(3000);
    auto handle = service.open(doc, options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    TEST_CHECK(events.geometry->tileCount > 40);
    handle.request(firstTiles(kTextTileRequestLimit));
    const auto asked = Clock::now();
    handle.select({.point = std::pair{20.0, 30.0}, .range = std::nullopt, .top = 0, .bottom = 400});
    pumpUntil([&] { return !events.answers.empty(); });
    const auto waited = std::chrono::duration<double, std::milli>(Clock::now() - asked).count();
    std::println(
        "a selection query behind {} queued tiles was answered after {:.1f} ms", kTextTileRequestLimit, waited
    );
    std::size_t before = 0;
    while (events.order[before] != 'S') {
      ++before;
    }
    const std::size_t tilesBefore = before - 1; // the layout came first
    TEST_CHECK(tilesBefore <= kTextTileOutboxLimit + 1);
    pumpUntil([&] { return events.tiles >= kTextTileRequestLimit - 1; });
    TEST_CHECK(events.answers.size() == 1);
  }

  // Two queries sent one after the other: the newest is always answered, last, and never before an older one.
  void aNewerQueryIsAnsweredLast() {
    TextTileService service;
    Events events;
    const auto doc = lines(3000);
    auto handle = service.open(doc, options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    TextTileLayout own(doc, options());
    const auto older = own.positionAt(20.0, 30.0);
    const auto newer = own.positionAt(20.0, 90.0);
    TEST_CHECK(older && newer && older != newer);
    handle.request(firstTiles(kTextTileRequestLimit));
    handle.select({.point = std::pair{20.0, 30.0}, .range = std::nullopt, .top = 0, .bottom = 400});
    handle.select({.point = std::pair{20.0, 90.0}, .range = std::nullopt, .top = 0, .bottom = 400});
    pumpUntil([&] { return !events.answers.empty() && events.answers.back().located == newer; });
    pumpUntil([&] { return events.tiles >= kTextTileRequestLimit - 2; });
    TEST_CHECK(events.answers.size() == 1 || events.answers.size() == 2);
    if (events.answers.size() == 2) {
      TEST_CHECK(events.answers.front().located == older); // taken before the second arrived, then the newest
    }
    TEST_CHECK(events.answers.back().located == newer);
  }

  // An answer the worker made for a layout that was replaced meanwhile is not delivered: the answer is made, and waits
  // in the main context's queue while the layout is made again.
  void anAnswerOfAnOlderLayoutIsDropped() {
    TextTileService service;
    Events events;
    auto handle = service.open(lines(200), options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    handle.select({.point = std::pair{20.0, 30.0}, .range = std::nullopt, .top = 0, .bottom = 400});
    // Without the main context running, a ready source says the worker has answered.
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    while (g_main_context_pending(nullptr) == FALSE && Clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(g_main_context_pending(nullptr) != FALSE);
    TEST_CHECK(events.answers.empty());
    handle.relayout(options());
    pumpUntil([&] { return std::ranges::count(events.order, 'L') == 2; });
    TEST_CHECK(events.answers.empty());
  }

  void aClosedDocumentAnswersNothing() {
    TextTileService service;
    Events events;
    auto handle = service.open(lines(100), options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    handle.select({.point = std::pair{20.0, 30.0}, .range = std::nullopt, .top = 0, .bottom = 400});
    handle.close();
    handle.select({.point = std::pair{20.0, 30.0}, .range = std::nullopt, .top = 0, .bottom = 400}); // no effect
    for (int i = 0; i < 50; ++i) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    TEST_CHECK(events.answers.empty());
  }
} // namespace

int main() {
  theAnswerIsTheLayoutsOwn();
  aQueryBehindTilesIsAnsweredFirst();
  aNewerQueryIsAnsweredLast();
  anAnswerOfAnOlderLayoutIsDropped();
  aClosedDocumentAnswersNothing();
  std::println("text-tile-service-selection: all checks passed");
  return 0;
}
