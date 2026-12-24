#include "incant/line_places.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <variant>

namespace luciole::incant {
  namespace {
    // Lines of one question: for each range its first line, and its last one with the line after it.
    constexpr std::size_t kLinesEach = 3;
    constexpr std::size_t kRangesAtOnce = kReadLimit / kLinesEach;

    struct Search {
      EditedText& text;
      std::uint64_t revision = 0;
      std::uint32_t lineCount = 0;
      std::vector<request::LineRange> lines;
      std::vector<Stretch> found;
      StretchesHandler done;
    };

    std::uint32_t endOf(const Row& row, const Row* next) {
      // A row that was cut off does not tell where its line ends; the next line begins after the line break.
      const bool cut = row.cut && next != nullptr;
      return cut ? next->position - 1 : row.position + static_cast<std::uint32_t>(row.text.size());
    }

    void askNext(std::shared_ptr<Search> search) {
      const auto first = search->found.size();
      const auto count = std::min(search->lines.size() - first, kRangesAtOnce);
      if (count == 0) {
        search->done(std::move(search->found));
        return;
      }
      std::vector<request::LineRange> ranges;
      ranges.reserve(count * 2);
      for (std::size_t i = first; i < first + count; ++i) {
        const auto& range = search->lines[i];
        const auto last = std::min(range.firstLine, search->lineCount - 1);
        ranges.push_back({.firstLine = last, .lineCount = 1});
        ranges.push_back(
            {.firstLine = range.lineCount > 0 ? range.firstLine + range.lineCount - 1 : last, .lineCount = 2}
        );
      }
      auto& text = search->text;
      text.ask(request::read(ranges), [search = std::move(search), first, count](const Reply& reply) mutable {
        const auto* lines = std::get_if<Lines>(&reply);
        const bool whole = lines != nullptr
            && lines->parts.size() == count * 2
            && std::ranges::none_of(lines->parts, [](const auto& part) { return part.rows.empty(); })
            && search->text.revision() == search->revision;
        if (!whole) {
          search->done(std::nullopt);
          return;
        }
        for (std::size_t i = 0; i < count; ++i) {
          const auto& range = search->lines[first + i];
          const auto& start = lines->parts[i * 2].rows.front();
          const auto& last = lines->parts[(i * 2) + 1].rows;
          const auto end = endOf(last[0], last.size() > 1 ? &last[1] : nullptr);
          if (range.lineCount > 0) {
            search->found.push_back({.start = start.position, .end = end});
          } else {
            const auto at = range.firstLine < search->lineCount ? start.position : end;
            search->found.push_back({.start = at, .end = at});
          }
        }
        askNext(std::move(search));
      });
    }
  } // namespace

  void askStretches(EditedText& text, std::vector<request::LineRange> lines, StretchesHandler done) {
    const auto count = text.rows().lineCount;
    const auto outside = [count](const request::LineRange& range) {
      return range.firstLine > count || range.lineCount > count - range.firstLine;
    };
    if (!text.settled() || text.closed() || std::ranges::any_of(lines, outside)) {
      done(std::nullopt);
      return;
    }
    askNext(
        std::make_shared<Search>(Search{
            .text = text,
            .revision = text.revision(),
            .lineCount = count,
            .lines = std::move(lines),
            .found = {},
            .done = std::move(done),
        })
    );
  }
} // namespace luciole::incant
