#include "ui/controls/markdown_items.h"

#include "editing/link_address.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <string_view>
#include <utility>

namespace luciole {
  namespace {
    using incant::Block;
    using incant::BlockKind;
    using incant::RunStyle;
    using incant::TextRun;

    bool has(const TextRun& run, std::uint8_t style) { return (run.style & style) != 0; }

    // A comment of the source is not for its reader.
    bool comment(const TextRun& run) {
      auto text = std::string_view(run.text);
      while (text.ends_with('\n')) {
        text.remove_suffix(1);
      }
      return has(run, RunStyle::kHtml) && text.starts_with("<!--") && text.ends_with("-->");
    }

    bool shows(const incant::MarkdownText& text) {
      return std::ranges::any_of(text, [](const TextRun& run) {
        return has(run, RunStyle::kImage) || (!run.text.empty() && !comment(run));
      });
    }

    // Calls `take(from, to)` for parts of the text that are short enough, cut after a blank where there is one.
    template <typename Take> void cutText(const incant::MarkdownText& text, Take take) {
      std::size_t from = 0;
      std::size_t at = 0;
      std::size_t blank = 0; // after the last one
      std::size_t breaks = 0;
      for (const auto& run : text) {
        for (const char c : run.text) {
          const bool starts = (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; // a character, not the rest of one
          if (starts && (at - from >= kMarkdownTextBytes || breaks >= kMarkdownTextBreaks)) {
            const auto cut = blank > from ? blank : at;
            take(from, cut);
            from = cut;
            breaks = 0;
          }
          ++at;
          if (c == ' ' || c == '\n') {
            blank = at;
          }
          breaks += c == '\n' ? 1 : 0;
        }
      }
      take(from, at);
    }

    void addItems(std::vector<MarkdownItem>& out, const Block& block, std::uint32_t index) {
      const auto add = [&](MarkdownItem item) {
        item.block = index;
        // What goes by the lines may rely on their order, whatever the engine says of a line inside a block.
        item.line = std::clamp(item.line, block.firstLine, block.lastLine);
        out.push_back(item);
      };
      using Kind = MarkdownItem::Kind;
      switch (block.kind) {
      case BlockKind::Code:
      case BlockKind::FrontMatter:
        for (std::uint32_t part = 0; part < std::max<std::size_t>(1, block.code.size()); ++part) {
          add({.kind = Kind::Code, .part = part, .line = block.codeLine + part});
        }
        break;
      case BlockKind::Table:
        for (std::uint32_t part = 0; part < block.rows.size(); ++part) {
          // Under the head is the line that says how the columns are aligned.
          add({.kind = Kind::TableRow, .part = part, .line = block.firstLine + part + (part > 0 ? 1 : 0)});
        }
        break;
      case BlockKind::Rule:
        add({.kind = Kind::Rule, .line = block.firstLine});
        break;
      case BlockKind::Paragraph:
      case BlockKind::Heading:
      case BlockKind::Image:
        if (shows(block.text)) {
          cutText(block.text, [&](std::size_t from, std::size_t to) {
            add({
                .kind = Kind::Text,
                .from = static_cast<std::uint32_t>(from),
                .to = static_cast<std::uint32_t>(to),
                .line = block.firstLine,
            });
          });
        }
        break;
      case BlockKind::Quote:
      case BlockKind::ListItem:
        break; // seen beside what they hold
      }
    }

    std::string imageWords(const TextRun& run, const std::vector<std::string>& targets) {
      auto name = std::string_view(run.text);
      if (name.empty() && run.image < targets.size()) {
        name = targets[run.image];
        name = name.substr(0, name.find_first_of("?#"));
        name = name.substr(name.find_last_of('/') + 1); // from the start when there is none
      }
      return name.empty() ? i18n::tr("editing.formatted.image-unnamed")
                          : i18n::tr("editing.formatted.image", "name", std::string(name));
    }

    std::string escaped(std::string_view text) {
      char* made = g_markup_escape_text(text.data(), static_cast<gssize>(text.size()));
      std::string out(made);
      g_free(made);
      return out;
    }
  } // namespace

  std::size_t MarkdownItems::at(std::uint32_t line) const {
    const auto after = std::ranges::upper_bound(items, line, {}, &MarkdownItem::line);
    if (after == items.begin()) {
      return 0;
    }
    // The first of those on the line it starts at.
    return static_cast<std::size_t>(
        std::ranges::lower_bound(items, std::prev(after)->line, {}, &MarkdownItem::line) - items.begin()
    );
  }

  MarkdownItems markdownItems(const std::vector<Block>& blocks) {
    MarkdownItems out;
    out.parents.reserve(blocks.size());
    out.firstOf.reserve(blocks.size());
    std::vector<std::uint32_t> open; // the quotes and list items around the block at hand
    const auto closeTo = [&](std::size_t depth) {
      while (open.size() > depth) {
        const auto block = open.back();
        open.pop_back();
        if (out.firstOf[block] == out.items.size()) {
          out.items.push_back({.kind = MarkdownItem::Kind::Marker, .block = block, .line = blocks[block].firstLine});
        }
      }
    };
    for (std::uint32_t i = 0; i < blocks.size(); ++i) {
      const auto& block = blocks[i];
      closeTo(block.depth);
      out.parents.push_back(open.empty() ? MarkdownItems::kNone : open.back());
      out.firstOf.push_back(static_cast<std::uint32_t>(out.items.size()));
      if (block.kind == BlockKind::Quote || block.kind == BlockKind::ListItem) {
        open.push_back(i);
      } else {
        addItems(out.items, block, i);
      }
    }
    closeTo(0);
    // A block starts at or after the one before it, but a part of that one may be on a later line.
    std::uint32_t reached = 0;
    for (auto& item : out.items) {
      item.line = reached = std::max(reached, item.line);
    }
    return out;
  }

  std::size_t markdownBytes(const incant::MarkdownText& text) {
    std::size_t bytes = 0;
    for (const auto& run : text) {
      bytes += run.text.size();
    }
    return bytes;
  }

  MarkdownLabel markdownLabel(
      const incant::MarkdownText& text, const std::vector<std::string>& targets, std::size_t from, std::size_t to,
      const MarkdownInks& inks
  ) {
    MarkdownLabel out;
    const auto end = markdownBytes(text);
    std::size_t at = 0;    // of the run in the strings
    std::size_t shown = 0; // bytes the markup shows
    for (const auto& run : text) {
      const auto begin = std::exchange(at, at + run.text.size());
      const bool image = has(run, RunStyle::kImage);
      const bool here = run.text.empty() ? begin >= from && (begin < to || to == end) : begin < to && at > from;
      if (!here || comment(run) || (run.text.empty() && !image)) {
        continue;
      }
      // The words for an image stand where its description starts, and in one item only.
      if (image && begin < from) {
        continue;
      }
      const auto first = std::max(begin, from) - begin;
      const auto words = image ? imageWords(run, targets) : run.text.substr(first, std::min(at, to) - begin - first);

      std::string open;
      std::string close;
      const auto wrap = [&](std::string_view tag, std::string_view attributes = {}) {
        open += "<" + std::string(tag) + std::string(attributes) + ">";
        close.insert(0, "</" + std::string(tag) + ">");
      };
      if (has(run, RunStyle::kStrong)) {
        wrap("b");
      }
      if (has(run, RunStyle::kEmphasis) || image) {
        wrap("i");
      }
      if (has(run, RunStyle::kStrikethrough)) {
        wrap("s");
      }
      if (has(run, RunStyle::kCode)) {
        wrap("span", std::format(R"( font_family="monospace" background="{}")", formatRgbHex(inks.codeBehind)));
      }
      const auto address = has(run, RunStyle::kLink) && run.link < targets.size()
          ? editing::openableAddress(targets[run.link])
          : std::nullopt;
      if (address) {
        wrap("span", std::format(R"( underline="single" foreground="{}")", formatRgbHex(inks.link)));
        // A link goes on through the runs of its text.
        if (!out.links.empty() && out.links.back().end == shown && out.links.back().address == *address) {
          out.links.back().end += words.size();
        } else {
          out.links.push_back({.start = shown, .end = shown + words.size(), .address = *address});
        }
      } else if (has(run, RunStyle::kHtml) || image) {
        wrap("span", std::format(R"( foreground="{}")", formatRgbHex(inks.quiet)));
      }
      out.markup.append(open).append(escaped(words)).append(close);
      shown += words.size();
    }
    return out;
  }
} // namespace luciole
