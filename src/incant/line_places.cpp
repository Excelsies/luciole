#include "incant/line_places.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <utility>
#include <variant>

namespace luciole::incant {
  namespace {
    struct Search {
      EditedText& text;
      std::uint64_t revision = 0;
      std::uint32_t lineCount = 0;
      std::vector<request::LineRange> lines;
      std::vector<std::uint32_t> wanted; // the lines whose places are needed, in order
      std::vector<Stretch> found;        // the first of them
      StretchesHandler done;
    };

    std::uint32_t endOf(const Row& row, const Row* next) {
      // A row that was cut off does not tell where its line ends; the next line begins after the line break.
      const bool cut = row.cut && next != nullptr;
      return cut ? next->position - 1 : row.position + static_cast<std::uint32_t>(row.text.size());
    }

    // For each range its first line, and its last one with the line after it.
    std::vector<std::uint32_t> linesFor(const std::vector<request::LineRange>& ranges, std::uint32_t lineCount) {
      std::vector<std::uint32_t> lines;
      lines.reserve(ranges.size() * 3);
      for (const auto& range : ranges) {
        const auto first = std::min(range.firstLine, lineCount - 1);
        const auto last = range.lineCount > 0 ? range.firstLine + range.lineCount - 1 : first;
        lines.push_back(first);
        lines.push_back(last);
        if (last + 1 < lineCount) {
          lines.push_back(last + 1);
        }
      }
      std::ranges::sort(lines);
      lines.erase(std::ranges::unique(lines).begin(), lines.end());
      return lines;
    }

    void finish(Search& search) {
      const auto placeOf = [&](std::uint32_t line) {
        return search
            .found[static_cast<std::size_t>(std::ranges::lower_bound(search.wanted, line) - search.wanted.begin())];
      };
      std::vector<Stretch> stretches;
      stretches.reserve(search.lines.size());
      for (const auto& range : search.lines) {
        const auto first = placeOf(std::min(range.firstLine, search.lineCount - 1));
        if (range.lineCount > 0) {
          stretches.push_back({.start = first.start, .end = placeOf(range.firstLine + range.lineCount - 1).end});
        } else {
          const auto at = range.firstLine < search.lineCount ? first.start : first.end;
          stretches.push_back({.start = at, .end = at});
        }
      }
      search.done(std::move(stretches));
    }

    void askNext(std::shared_ptr<Search> search) {
      const auto first = search->found.size();
      if (first == search->wanted.size()) {
        finish(*search);
        return;
      }
      auto together = readTogether(std::span(search->wanted).subspan(first), kBesideRead);
      ++together.ranges.back().lineCount; // the line after one that is cut off
      auto& text = search->text;
      text.ask(
          request::read(together.ranges),
          [search = std::move(search), first, count = together.lines,
           parts = together.ranges.size()](const Reply& reply) mutable {
            const auto* lines = std::get_if<Lines>(&reply);
            if (lines == nullptr || lines->parts.size() != parts || search->text.revision() != search->revision) {
              search->done(std::nullopt);
              return;
            }
            auto part = lines->parts.begin();
            for (std::size_t i = first; i < first + count; ++i) {
              const auto line = search->wanted[i];
              while (part != lines->parts.end() && line >= part->firstLine + part->rows.size()) {
                ++part;
              }
              if (part == lines->parts.end() || line < part->firstLine) {
                search->done(std::nullopt);
                return;
              }
              const auto at = line - part->firstLine;
              const auto* const next = at + 1 < part->rows.size() ? &part->rows[at + 1] : nullptr;
              search->found.push_back({.start = part->rows[at].position, .end = endOf(part->rows[at], next)});
            }
            askNext(std::move(search));
          }
      );
    }
  } // namespace

  ReadTogether readTogether(std::span<const std::uint32_t> lines, std::uint32_t beside) {
    ReadTogether out;
    std::uint32_t all = 0;
    std::uint32_t end = 0; // after the last range
    for (const auto line : lines) {
      const bool on = !out.ranges.empty() && line - end <= beside;
      const auto more = on ? line + 1 - end : 1;
      if (all + more >= kReadLimit) {
        break;
      }
      all += more;
      if (on) {
        out.ranges.back().lineCount += more;
      } else {
        out.ranges.push_back({.firstLine = line, .lineCount = 1});
      }
      end = line + 1;
      ++out.lines;
    }
    return out;
  }

  void askStretches(EditedText& text, std::vector<request::LineRange> lines, StretchesHandler done) {
    const auto count = text.rows().lineCount;
    const auto outside = [count](const request::LineRange& range) {
      return range.firstLine > count || range.lineCount > count - range.firstLine;
    };
    if (!text.settled() || text.closed() || std::ranges::any_of(lines, outside)) {
      done(std::nullopt);
      return;
    }
    auto wanted = linesFor(lines, count);
    askNext(
        std::make_shared<Search>(Search{
            .text = text,
            .revision = text.revision(),
            .lineCount = count,
            .lines = std::move(lines),
            .wanted = std::move(wanted),
            .found = {},
            .done = std::move(done),
        })
    );
  }
} // namespace luciole::incant
