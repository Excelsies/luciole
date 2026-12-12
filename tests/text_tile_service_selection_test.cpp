#include "formats/styled_text.h"
#include "imaging/text_tile_service.h"
#include "test_check.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <glib.h>
#include <map>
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
    const auto box = own.characterBox(from);
    TEST_CHECK(box.has_value());
    handle.select({.point = std::pair{box->x + 1.0, box->y + 2.0}, .caret = std::nullopt});
    pumpUntil([&] { return !events.answers.empty(); });
    TEST_CHECK(events.answers.size() == 1);
    TEST_CHECK(events.answers[0].located == own.positionAt(box->x + 1.0, box->y + 2.0));
    // The caret's box is the layout's own character box; a position the document does not hold has none.
    handle.select({.point = std::nullopt, .caret = TextPosition{.block = 0, .line = 4, .column = 3}});
    pumpUntil([&] { return events.answers.size() == 2; });
    const auto caret = own.characterBox({.block = 0, .line = 4, .column = 3});
    TEST_CHECK(caret.has_value() && events.answers[1].caretBox.has_value());
    TEST_NEAR(events.answers[1].caretBox->x, caret->x, 0.01);
    TEST_NEAR(events.answers[1].caretBox->y, caret->y, 0.01);
    handle.select({.point = std::nullopt, .caret = TextPosition{.block = 9, .line = 0, .column = 0}});
    pumpUntil([&] { return events.answers.size() == 3; });
    TEST_CHECK(!events.answers[2].caretBox.has_value());
    // A query with nothing in it still answers, so the view knows the selection is gone.
    handle.select({.point = std::nullopt, .caret = std::nullopt});
    pumpUntil([&] { return events.answers.size() == 4; });
    TEST_CHECK(!events.answers[3].located && !events.answers[3].caretBox);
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
    handle.select({.point = std::pair{20.0, 30.0}, .caret = std::nullopt});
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
    handle.select({.point = std::pair{20.0, 30.0}, .caret = std::nullopt});
    handle.select({.point = std::pair{20.0, 90.0}, .caret = std::nullopt});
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
    handle.select({.point = std::pair{20.0, 30.0}, .caret = std::nullopt});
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

  // The pixel of a tile at a device point of the document.
  std::array<std::uint8_t, 3> pixelAt(const TextTile& tile, int x, int y) {
    const auto at =
        ((static_cast<std::size_t>(y - tile.top) * static_cast<std::size_t>(tile.width)) + static_cast<std::size_t>(x))
        * 4;
    return {tile.rgba[at], tile.rgba[at + 1], tile.rgba[at + 2]};
  }

  struct Tiles {
    std::map<std::size_t, TextTile> byIndex;
    std::vector<std::uint64_t> laidOut;
    std::vector<TextTileGeometry> geometries;
    std::uint64_t tileRevision = 0;
  };

  TextTileEvents tileRecorder(Tiles& into) {
    return {
        .laidOut =
            [&into](std::uint64_t revision, std::expected<TextTileGeometry, std::string> geometry) {
              TEST_CHECK(geometry.has_value());
              into.laidOut.push_back(revision);
              into.geometries.push_back(*geometry);
            },
        .tile =
            [&into](std::uint64_t revision, std::size_t index, std::expected<TextTile, std::string> tile) {
              TEST_CHECK(tile.has_value());
              into.tileRevision = revision;
              into.byIndex[index] = std::move(*tile);
            },
    };
  }

  TextTileOptions selectingOptions() {
    auto out = options();
    out.theme.selection = rgbHex(0x2A3A78);
    return out;
  }

  // Drawing a selection is a new revision of the same layout: the geometry is the same, the tiles drawn after it carry
  // the selection behind their text, and a selection of none takes it away.
  void aSelectionIsPaintedAsANewRevision() {
    TextTileService service;
    Tiles tiles;
    const auto doc = lines(300);
    auto handle = service.open(doc, selectingOptions(), tileRecorder(tiles));
    pumpUntil([&] { return !tiles.laidOut.empty(); });
    TEST_CHECK(handle.revision() == 1);
    const TextSelectionRange range{
        TextPosition{.block = 0, .line = 3, .column = 2}, TextPosition{.block = 0, .line = 5, .column = 4}
    };
    TextTileLayout own(doc, selectingOptions());
    const auto inside = own.characterBox({.block = 0, .line = 4, .column = 0});
    TEST_CHECK(inside.has_value());
    const int x = static_cast<int>(inside->x) + 1;
    const int y = static_cast<int>(inside->y) + 1;
    TEST_CHECK(handle.paintSelection(range) == 2);
    pumpUntil([&] { return tiles.laidOut.size() == 2; });
    TEST_CHECK(tiles.laidOut[1] == 2);
    TEST_CHECK(tiles.geometries[1] == tiles.geometries[0]);
    handle.request(firstTiles(1));
    pumpUntil([&] { return tiles.byIndex.contains(0); });
    TEST_CHECK(tiles.tileRevision == 2);
    // The top left of line 4's first cell is background in the selection's color: no glyph pixel is flat blue 2A3A78.
    const auto painted = pixelAt(tiles.byIndex[0], x, y);
    TEST_CHECK((painted == std::array<std::uint8_t, 3>{0x2A, 0x3A, 0x78}));
    TEST_CHECK(handle.paintSelection(std::nullopt) == 3);
    pumpUntil([&] { return tiles.laidOut.size() == 3; });
    tiles.byIndex.clear();
    handle.request(firstTiles(1));
    pumpUntil([&] { return tiles.byIndex.contains(0); });
    TEST_CHECK((pixelAt(tiles.byIndex[0], x, y) == std::array<std::uint8_t, 3>{0x10, 0x10, 0x10}));
  }

  // A layout still queued draws the selection asked for after it, and no layout of the older revision arrives.
  void aSelectionAskedBehindAQueuedLayoutIsPartOfIt() {
    TextTileService service;
    Tiles tiles;
    const auto doc = lines(300);
    auto handle = service.open(doc, selectingOptions(), tileRecorder(tiles));
    pumpUntil([&] { return !tiles.laidOut.empty(); });
    TextTileLayout own(doc, selectingOptions());
    const auto inside = own.characterBox({.block = 0, .line = 4, .column = 0});
    TEST_CHECK(inside.has_value());
    const auto newer = handle.relayout(selectingOptions());
    TEST_CHECK(
        handle.paintSelection(
            TextSelectionRange{
                TextPosition{.block = 0, .line = 3, .column = 0}, TextPosition{.block = 0, .line = 6, .column = 0}
            }
        )
        == newer + 1
    );
    pumpUntil([&] { return tiles.laidOut.back() == newer + 1; });
    handle.request(firstTiles(1));
    pumpUntil([&] { return tiles.byIndex.contains(0); });
    TEST_CHECK(
        (pixelAt(tiles.byIndex[0], static_cast<int>(inside->x) + 1, static_cast<int>(inside->y) + 1)
         == std::array<std::uint8_t, 3>{0x2A, 0x3A, 0x78})
    );
    TEST_CHECK(std::ranges::count(tiles.laidOut, newer) == 0);
  }

  void aClosedDocumentPaintsNothing() {
    TextTileService service;
    Tiles tiles;
    auto handle = service.open(lines(10), selectingOptions(), tileRecorder(tiles));
    pumpUntil([&] { return !tiles.laidOut.empty(); });
    handle.close();
    TEST_CHECK(handle.paintSelection(std::nullopt) == 0);
  }

  void aClosedDocumentAnswersNothing() {
    TextTileService service;
    Events events;
    auto handle = service.open(lines(100), options(), recorder(events));
    pumpUntil([&] { return events.geometry.has_value(); });
    handle.select({.point = std::pair{20.0, 30.0}, .caret = std::nullopt});
    handle.close();
    handle.select({.point = std::pair{20.0, 30.0}, .caret = std::nullopt}); // no effect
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
  aSelectionIsPaintedAsANewRevision();
  aSelectionAskedBehindAQueuedLayoutIsPartOfIt();
  aClosedDocumentPaintsNothing();
  std::println("text-tile-service-selection: all checks passed");
  return 0;
}
