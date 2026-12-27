#include "ui/controls/markdown_items.h"

#include "editing/link_address.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <format>
#include <glib.h>
#include <initializer_list>
#include <iterator>
#include <pango/pango.h>
#include <string_view>
#include <utility>
#include <vector>

namespace luciole {
  namespace {
    using incant::Block;
    using incant::BlockKind;
    using incant::RunStyle;
    using incant::TextRun;

    constexpr std::size_t kLongestCluster = 64; // bytes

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

    // What marks a text off without being part of its last word.
    std::string_view withoutClosers(std::string_view text) {
      for (bool more = true; more;) {
        more = false;
        for (const std::string_view closer : {")", "]", "\"", "'", "”", "’", "»"}) {
          if (text.ends_with(closer)) {
            text.remove_suffix(closer.size());
            more = true;
          }
        }
      }
      return text;
    }

    bool endsWithAny(std::string_view text, std::initializer_list<std::string_view> ends) {
      return std::ranges::any_of(ends, [&](std::string_view end) { return text.ends_with(end); });
    }

    // The bytes before a place, in its run or in the one before: enough to tell what ends there.
    std::string_view before(const incant::MarkdownText& text, MarkdownPlace place) {
      constexpr std::size_t kEnough = 12;
      auto run = place.run;
      std::size_t byte = place.byte;
      if (byte == 0 && run > 0) {
        byte = text[--run].text.size();
      }
      const auto from = byte - std::min(byte, kEnough);
      return run < text.size() ? std::string_view(text[run].text).substr(from, byte - from) : std::string_view();
    }

    // A place in a line where a text can be cut, the higher the better.
    enum class Cut : std::uint8_t { None, Word, Sentence, Line };
    Cut cutAt(const incant::MarkdownText& text, MarkdownPlace place) {
      auto shown = before(text, place);
      if (endsWithAny(shown, {"。", "！", "？"})) {
        return Cut::Sentence;
      }
      if (!shown.ends_with(' ')) {
        return Cut::None;
      }
      shown.remove_suffix(1);
      if (shown.empty() && place.byte > 0) {
        shown = before(text, {.run = place.run, .byte = 0}); // the blank is the first of its run
      }
      return endsWithAny(withoutClosers(shown), {".", "!", "?", "…", ":"}) ? Cut::Sentence : Cut::Word;
    }

    bool starts(char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; } // a character

    bool flagHalf(gunichar c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }
    // Thai and Lao AM: the caret may stand before it, but part of it is written over the letter it follows.
    bool overTheLast(gunichar c) { return c == 0x0E33 || c == 0x0EB3; }

    // The last place up to `to` that is not inside of what is written as one character, unless that alone is longer
    // than most or goes on from `from`, which is a place only with `mayBeNone`. `text` is valid UTF-8.
    std::size_t betweenCharacters(std::string_view text, std::size_t from, std::size_t to, bool mayBeNone = false) {
      const auto toStart = [&](std::size_t at) {
        while (at < text.size() && at > from && !starts(text[at])) {
          --at; // at most three times
        }
        return at;
      };
      const auto character = [&](std::size_t at) { return at < text.size() ? g_utf8_get_char(text.data() + at) : 0; };
      to = toStart(to);
      auto near = toStart(to - std::min(to - from, kLongestCluster));
      // Two halves make a flag, so which of them go together is known from the first one only.
      while (near > from && flagHalf(character(near))) {
        near = toStart(near - 1);
      }
      const auto beyond = toStart(std::min(to + kLongestCluster, text.size()));
      const auto around = text.substr(near, beyond - near);
      std::vector<PangoLogAttr> places(static_cast<std::size_t>(std::ranges::count_if(around, starts)) + 1);
      pango_get_log_attrs(
          around.data(), static_cast<int>(around.size()), -1, pango_language_get_default(), places.data(),
          static_cast<int>(places.size())
      );
      auto place = static_cast<std::size_t>(std::ranges::count_if(text.substr(near, to - near), starts));
      auto at = to;
      while (at > near && (places[place].is_cursor_position == 0 || overTheLast(character(at)))) {
        at = toStart(at - 1);
        --place;
      }
      return at > near || (mayBeNone && at == from) ? at : to;
    }

    template <typename Add> void addText(Add add, const Block& block) {
      std::size_t all = 0;
      for (const auto& run : block.text) {
        all += run.text.size();
      }
      const double lines = block.lastLine - block.firstLine + 1.0;
      std::size_t passed = 0; // bytes of the runs before `from`
      std::uint32_t counted = 0;
      for (MarkdownPlace from; from.run < block.text.size();) {
        for (; counted < from.run; ++counted) {
          passed += block.text[counted].text.size();
        }
        const double share = all > 0 ? static_cast<double>(passed + from.byte) / static_cast<double>(all) : 0;
        const auto part = markdownPart(block.text, from, kMarkdownTextBytes);
        add({
            .kind = MarkdownItem::Kind::Text,
            .text = part,
            .line = block.firstLine,
            .at = share * lines,
        });
        from = markdownAfter(block.text, part.to);
      }
    }

    template <typename Add> void addCode(Add add, const Block& block, std::uint32_t part) {
      const auto text = part < block.code.size() ? std::string_view(block.code[part].text) : std::string_view();
      std::size_t from = 0;
      do {
        auto to = text.size();
        if (to - from > kMarkdownCodeBytes) {
          to = betweenCharacters(text, from, from + kMarkdownCodeBytes);
        }
        const double share = text.empty() ? 0 : static_cast<double>(from) / static_cast<double>(text.size());
        add({
            .kind = MarkdownItem::Kind::Code,
            .part = part,
            .text =
                {
                    .from = {.byte = static_cast<std::uint32_t>(from)},
                    .to = {.byte = static_cast<std::uint32_t>(to)},
                },
            .line = block.codeLine + part,
            .at = share,
        });
        from = to;
      } while (from < text.size());
    }

    void addItems(std::vector<MarkdownItem>& out, const Block& block, std::uint32_t index) {
      const auto add = [&](MarkdownItem item) {
        item.block = index;
        // What goes by the lines may rely on their order, whatever the engine says of a line inside a block.
        item.line = std::clamp(item.line, block.firstLine, block.lastLine);
        item.at = std::min(item.line + item.at, block.lastLine + 1.0); // it came as a distance from the line
        item.line = std::min(static_cast<std::uint32_t>(item.at), block.lastLine);
        out.push_back(item);
      };
      using Kind = MarkdownItem::Kind;
      switch (block.kind) {
      case BlockKind::Code:
      case BlockKind::FrontMatter:
        for (std::uint32_t part = 0; part < std::max<std::size_t>(1, block.code.size()); ++part) {
          addCode(add, block, part);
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
          addText(add, block);
        }
        break;
      case BlockKind::Quote:
      case BlockKind::ListItem:
        break; // seen beside what they hold
      }
    }

    // The name of a file that an address leads to, or nothing for one that names none.
    std::string nameFrom(std::string_view address) {
      constexpr std::size_t kLongestAddress = 2048;
      constexpr std::string_view kData = "data:";
      if (address.size() > kLongestAddress
          || (address.size() >= kData.size() && g_ascii_strncasecmp(address.data(), kData.data(), kData.size()) == 0)) {
        return {};
      }
      address = address.substr(0, address.find_first_of("?#"));
      address = address.substr(address.find_last_of('/') + 1); // from the start when there is none
      std::size_t length = 0;
      for (std::size_t at = 0; at < address.size(); ++at) {
        if (starts(address[at]) && ++length > kMarkdownNameLength) {
          return std::string(address.substr(0, at)) + "…";
        }
      }
      return std::string(address);
    }

    std::string imageWords(std::string_view description, const TextRun& run, const MarkdownTargets& targets) {
      const auto name = !run.text.empty() ? std::string(description) : nameFrom(targets.address(run.image));
      return name.empty() ? i18n::tr("editing.formatted.image-unnamed")
                          : i18n::tr("editing.formatted.image", "name", name);
    }

    std::string escaped(std::string_view text) {
      char* made = g_markup_escape_text(text.data(), static_cast<gssize>(text.size()));
      std::string out(made);
      g_free(made);
      return out;
    }
  } // namespace

  std::size_t MarkdownItems::at(double place) const {
    const auto next = std::ranges::upper_bound(items, place, {}, &MarkdownItem::at);
    if (next == items.begin()) {
      return 0;
    }
    return static_cast<std::size_t>(
        std::ranges::lower_bound(items, std::prev(next)->at, {}, &MarkdownItem::at) - items.begin()
    );
  }

  std::optional<double> MarkdownItems::after(std::size_t item) const {
    const auto next = std::ranges::upper_bound(items, items[item].at, {}, &MarkdownItem::at);
    return next == items.end() ? std::nullopt : std::optional(next->at);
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
          const auto line = blocks[block].firstLine;
          out.items.push_back(
              {.kind = MarkdownItem::Kind::Marker, .block = block, .line = line, .at = static_cast<double>(line)}
          );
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
    std::uint32_t line = 0;
    double at = 0;
    for (auto& item : out.items) {
      item.line = line = std::max(line, item.line);
      item.at = at = std::max({at, item.at, static_cast<double>(line)});
    }
    return out;
  }

  MarkdownPlace markdownAfter(const incant::MarkdownText& text, MarkdownPlace to) {
    // The break at the end of a part ends the line there, and is not one more in the next.
    if (to.run < text.size() && to.byte < text[to.run].text.size() && text[to.run].text[to.byte] == '\n') {
      ++to.byte;
    }
    // Nor does a part begin with what shows nothing.
    while (to.run < text.size() && (to.byte > 0 || !has(text[to.run], RunStyle::kImage))) {
      const auto& run = text[to.run];
      if (to.byte < run.text.size() && !comment(run)) {
        break;
      }
      to = {.run = to.run + 1};
    }
    return to;
  }

  MarkdownPart markdownPart(const incant::MarkdownText& text, MarkdownPlace from, std::size_t bytes) {
    std::size_t cost = 0;
    std::size_t breaks = 0;
    char previous = 0;
    struct {
      MarkdownPlace place;
      Cut cut = Cut::None;
      bool late = false; // past half of what may be in the part
    } best;
    const auto end = MarkdownPlace{.run = static_cast<std::uint32_t>(text.size())};
    for (auto place = from; place.run < text.size(); place = {.run = place.run + 1}) {
      const auto& run = text[place.run];
      if (comment(run)) {
        continue;
      }
      cost += kMarkdownRunCost + (has(run, RunStyle::kImage) && run.text.empty() ? kMarkdownNameLength : 0);
      for (; place.byte <= run.text.size(); ++place.byte) {
        const bool last = place.byte == run.text.size();
        if (!last && !starts(run.text[place.byte])) {
          previous = run.text[place.byte];
          ++cost;
          continue;
        }
        if (place != from) {
          const bool line = !last && run.text[place.byte] == '\n';
          const bool may = previous == ' ' || static_cast<unsigned char>(previous) >= 0x80U;
          const auto cut = line ? Cut::Line : may ? cutAt(text, place) : Cut::None;
          const bool late = cost * 2 >= bytes;
          // A better one counts for more than a later one, but a part is not made short for it.
          if (cut != Cut::None && (cut >= best.cut || (late && !best.late))) {
            best = {.place = place, .cut = cut, .late = late};
          }
          if (cost >= bytes || (line && breaks + 1 >= kMarkdownTextBreaks)) {
            if (markdownAfter(text, place).run >= text.size()) {
              return {.from = from, .to = end};
            }
            auto to = best.cut != Cut::None ? best.place : place;
            const bool sameRun = to.run == from.run;
            to.byte = static_cast<std::uint32_t>(
                betweenCharacters(text[to.run].text, sameRun ? from.byte : 0, to.byte, !sameRun)
            );
            return {.from = from, .to = to};
          }
        }
        if (!last) {
          previous = run.text[place.byte];
          breaks += run.text[place.byte] == '\n' ? 1 : 0;
          ++cost;
        }
      }
    }
    return {.from = from, .to = end};
  }

  MarkdownLength markdownLength(const incant::MarkdownText& text, MarkdownPart part) {
    MarkdownLength out;
    std::size_t word = 0;
    const auto add = [&](std::size_t characters) {
      out.all += characters;
      word += characters;
      out.word = std::max(out.word, word);
    };
    for (auto index = part.from.run; index < text.size() && index <= part.to.run; ++index) {
      const auto& run = text[index];
      const std::size_t first = index == part.from.run ? part.from.byte : 0;
      const std::size_t last = index == part.to.run ? part.to.byte : run.text.size();
      if (comment(run)) {
        continue;
      }
      if (has(run, RunStyle::kImage) && run.text.empty() && index != part.to.run) {
        word = 0;
        add(kMarkdownNameLength); // its name can be that long
      }
      for (std::size_t at = first; at < last; ++at) {
        if (run.text[at] == ' ' || run.text[at] == '\n') {
          word = 0;
          ++out.all;
        } else if (starts(run.text[at])) {
          add(1);
        }
      }
    }
    return out;
  }

  std::string_view MarkdownTargets::address(std::uint32_t target) const {
    return target < m_addresses.size() ? std::string_view(m_addresses[target]) : std::string_view();
  }

  const std::optional<std::string>& MarkdownTargets::openable(std::uint32_t target) const {
    const auto [known, isNew] = m_openable.try_emplace(target);
    if (isNew) {
      known->second = editing::openableAddress(address(target));
    }
    return known->second;
  }

  MarkdownLabel markdownLabel(
      const incant::MarkdownText& text, const MarkdownTargets& targets, MarkdownPart part, const MarkdownInks& inks,
      bool apart
  ) {
    MarkdownLabel out;
    for (auto index = part.from.run; index < text.size() && index <= part.to.run; ++index) {
      const auto& run = text[index];
      const std::size_t first = index == part.from.run ? part.from.byte : 0;
      const std::size_t last = index == part.to.run ? part.to.byte : run.text.size();
      const bool image = has(run, RunStyle::kImage) && first == 0; // what follows in another part is only text
      if (comment(run) || first > last || (first == last && (!image || index == part.to.run))) {
        continue;
      }
      const auto own = std::string_view(run.text).substr(first, last - first);
      auto words = image ? imageWords(own, run, targets) : std::string(own);
      if (apart) {
        std::ranges::replace(words, ' ', '\n');
      }

      std::string open;
      std::string close;
      const auto wrap = [&](std::string_view tag, std::string_view attributes = {}) {
        open += "<" + std::string(tag) + std::string(attributes) + ">";
        close.insert(0, "</" + std::string(tag) + ">");
      };
      if (has(run, RunStyle::kStrong)) {
        wrap("b");
      }
      if (has(run, RunStyle::kEmphasis) || has(run, RunStyle::kImage)) {
        wrap("i");
      }
      if (has(run, RunStyle::kStrikethrough)) {
        wrap("s");
      }
      if (has(run, RunStyle::kCode)) {
        wrap("span", std::format(R"( font_family="monospace" background="{}")", formatRgbHex(inks.codeBehind)));
      }
      static const std::optional<std::string> kNoLink;
      const auto& address = has(run, RunStyle::kLink) ? targets.openable(run.link) : kNoLink;
      if (address) {
        wrap("span", std::format(R"( underline="single" foreground="{}")", formatRgbHex(inks.link)));
        // A link goes on through the runs of its text.
        if (!out.links.empty() && out.links.back().end == out.bytes && out.links.back().address == *address) {
          out.links.back().end += words.size();
        } else {
          out.links.push_back({.start = out.bytes, .end = out.bytes + words.size(), .address = *address});
        }
      } else if (has(run, RunStyle::kHtml) || has(run, RunStyle::kImage)) {
        wrap("span", std::format(R"( foreground="{}")", formatRgbHex(inks.quiet)));
      }
      out.markup.append(open).append(escaped(words)).append(close);
      out.bytes += words.size();
    }
    return out;
  }

  void addWords(MarkdownLabel& label, std::string_view words, const Color& color) {
    label.markup += std::format(R"(<span foreground="{}">{}</span>)", formatRgbHex(color), escaped(words));
    label.bytes += words.size();
  }

  void addLink(MarkdownLabel& label, std::string_view words, MarkdownLabel::Link link, const Color& color) {
    link.start = label.bytes;
    link.end = label.bytes + words.size();
    label.links.push_back(std::move(link));
    label.markup +=
        std::format(R"(<span underline="single" foreground="{}">{}</span>)", formatRgbHex(color), escaped(words));
    label.bytes += words.size();
  }
} // namespace luciole
