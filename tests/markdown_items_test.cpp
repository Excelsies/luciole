#include "test_check.h"
#include "ui/controls/markdown_items.h"

#include <print>
#include <string>
#include <vector>

// The parts a Markdown document is laid out in, and the markup of its texts.
namespace {
  using namespace luciole;
  using incant::Block;
  using incant::BlockKind;
  using incant::RunStyle;
  using Kind = MarkdownItem::Kind;

  Block block(BlockKind kind, std::uint32_t first, std::uint32_t last, std::uint8_t depth = 0) {
    Block out;
    out.kind = kind;
    out.firstLine = first;
    out.lastLine = last;
    out.depth = depth;
    return out;
  }
  Block paragraph(std::uint32_t line, std::string text, std::uint8_t depth = 0) {
    auto out = block(BlockKind::Paragraph, line, line, depth);
    out.text.push_back({.text = std::move(text)});
    return out;
  }
  Block holder(BlockKind kind, std::uint32_t line, std::uint8_t depth) { return block(kind, line, line + 9, depth); }
  std::vector<std::pair<Kind, std::uint32_t>> kindsAndLines(const MarkdownItems& all) {
    std::vector<std::pair<Kind, std::uint32_t>> out;
    for (const auto& item : all.items) {
      out.emplace_back(item.kind, item.line);
    }
    return out;
  }
  using KindsAndLines = std::vector<std::pair<Kind, std::uint32_t>>;

  void splitsBlocks() {
    auto code = block(BlockKind::Code, 2, 5);
    code.codeLine = 3;
    code.code = {{.text = "a", .tokens = {}}, {.text = "b", .tokens = {}}};
    auto table = block(BlockKind::Table, 7, 10);
    table.rows.resize(3);
    auto empty = block(BlockKind::Code, 12, 13);
    empty.codeLine = 13;
    const auto rule = block(BlockKind::Rule, 15, 15);
    const auto all = markdownItems({paragraph(0, "x"), code, table, empty, rule});
    TEST_CHECK(
        (kindsAndLines(all)
         == KindsAndLines{
             {Kind::Text, 0},
             {Kind::Code, 3},
             {Kind::Code, 4},
             {Kind::TableRow, 7},
             {Kind::TableRow, 9},
             {Kind::TableRow, 10},
             {Kind::Code, 13},
             {Kind::Rule, 15}
         })
    );
    TEST_CHECK(all.at(0) == 0 && all.at(2) == 0 && all.at(4) == 2 && all.at(8) == 3 && all.at(99) == 7);
    // Lines past the block's own do not break the order.
    code.codeLine = 40;
    const auto odd = markdownItems({code, paragraph(6, "x")});
    TEST_CHECK((kindsAndLines(odd) == KindsAndLines{{Kind::Code, 5}, {Kind::Code, 5}, {Kind::Text, 6}}));
    TEST_CHECK(odd.at(5) == 0 && odd.after(0) == 6);
    code = block(BlockKind::Code, 2, 9);
    code.codeLine = 8;
    code.code.resize(2);
    const auto within = markdownItems({code, paragraph(5, "x")});
    TEST_CHECK((kindsAndLines(within) == KindsAndLines{{Kind::Code, 8}, {Kind::Code, 9}, {Kind::Text, 9}}));
    TEST_CHECK(markdownItems({}).items.empty() && markdownItems({}).at(3) == 0);
  }

  void nestsBlocks() {
    using enum BlockKind;
    // A list item in a quote, an empty item, and one that holds an empty one.
    const auto all = markdownItems(
        {holder(Quote, 0, 0), holder(ListItem, 0, 1), paragraph(0, "a", 2), holder(ListItem, 1, 1),
         holder(ListItem, 2, 0), holder(ListItem, 2, 1), paragraph(4, "b")}
    );
    constexpr auto kNone = MarkdownItems::kNone;
    TEST_CHECK((all.parents == std::vector<std::uint32_t>{kNone, 0, 1, 0, kNone, 4, kNone}));
    TEST_CHECK(
        (kindsAndLines(all) == KindsAndLines{{Kind::Text, 0}, {Kind::Marker, 1}, {Kind::Marker, 2}, {Kind::Text, 4}})
    );
    TEST_CHECK(all.items[1].block == 3 && all.items[2].block == 5);
    TEST_CHECK((all.firstOf == std::vector<std::uint32_t>{0, 0, 0, 1, 2, 2, 3}));
    // A depth that skips a level holds on to what is there.
    TEST_CHECK(markdownItems({paragraph(0, "a", 7)}).parents.front() == kNone);
  }

  std::string repeated(std::string_view text, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
      out += text;
    }
    return out;
  }
  std::vector<std::string> cuts(const std::string& text) {
    std::vector<std::string> out;
    for (const auto& item : markdownItems({paragraph(0, text)}).items) {
      TEST_CHECK(item.text.from.run == 0);
      out.push_back(text.substr(
          item.text.from.byte, item.text.to.run > 0 ? std::string::npos : item.text.to.byte - item.text.from.byte
      ));
    }
    return out;
  }
  std::string joined(const std::vector<std::string>& parts, std::string_view between = {}) {
    std::string out;
    for (const auto& part : parts) {
      out += (out.empty() ? "" : std::string(between)) + part;
    }
    return out;
  }

  void cutsLongTexts() {
    // Between two words when there is no better place, between two characters when there is no blank.
    const auto words = repeated("word ", 2000);
    const auto parts = cuts(words);
    TEST_CHECK(parts.size() == 3 && joined(parts) == words);
    for (const auto& part : parts) {
      TEST_CHECK(part.size() <= kMarkdownTextBytes && part.ends_with(' '));
    }
    const auto dense = "x" + repeated("\xC3\xA9", 3000);
    const auto pieces = cuts(dense);
    TEST_CHECK(pieces.size() == 2 && joined(pieces) == dense);
    for (const auto& piece : pieces) {
      TEST_CHECK(piece.size() <= kMarkdownTextBytes + 4 && (static_cast<unsigned char>(piece[0]) & 0xC0U) != 0x80U);
    }
    TEST_CHECK(cuts("short").size() == 1);
    // Nor inside of what is written as one character: a letter with its marks, Thai, an emoji of several and a flag.
    for (const std::string whole :
         {"e\xCC\x81", "\xE0\xB8\x97\xE0\xB8\xB5\xE0\xB9\x88", "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
          "\xE0\xB8\x81\xE0\xB8\xB3", "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA"}) {
      for (std::size_t before = 0; before < whole.size(); ++before) {
        const auto text = std::string(before, 'x') + repeated(whole, 10'000 / whole.size());
        const auto clusters = cuts(text);
        TEST_CHECK(clusters.size() >= 3 && joined(clusters) == text);
        for (std::size_t i = 0; i < clusters.size(); ++i) {
          TEST_CHECK((clusters[i].size() - (i == 0 ? before : 0)) % whole.size() == 0);
        }
      }
    }
    // Also where the first one of a run is what does not fit any more.
    const std::string marked = "e\xCC\x81";
    for (std::size_t before = kMarkdownTextBytes - 60; before + (2 * kMarkdownRunCost) < kMarkdownTextBytes; ++before) {
      auto runs = paragraph(0, std::string(before, 'x'));
      runs.text.push_back({.style = RunStyle::kStrong, .text = repeated(marked, 100)});
      const auto parts = markdownItems({runs}).items;
      TEST_CHECK(parts.size() == 2 && (parts[0].text.to == parts[1].text.from));
      TEST_CHECK(parts[0].text.to.run == 1 && parts[0].text.to.byte % marked.size() == 0);
    }
    // Marks without an end are cut all the same.
    TEST_CHECK(joined(cuts("a" + repeated("\xCC\x81", 10'000))).size() == 20'001);

    // A comment after the last line that fits is no part of its own, and none begins with one.
    const auto lines = repeated("a\n", kMarkdownTextBreaks);
    const incant::TextRun comment{.style = RunStyle::kHtml, .text = "<!-- c -->"};
    auto remarked = paragraph(0, lines);
    remarked.text.push_back(comment);
    TEST_CHECK(markdownItems({remarked}).items.size() == 1);
    remarked.text.push_back({.text = "b"});
    const auto after = markdownItems({remarked}).items;
    TEST_CHECK(after.size() == 2 && after[1].text.from.run == 2);

    // After a sentence rather than in one, and after a line of the text rather than a sentence.
    const auto sentences = repeated("A sentence of some words (and a remark.) ", 300);
    for (const auto& part : cuts(sentences)) {
      TEST_CHECK(part.ends_with("remark.) "));
    }
    TEST_CHECK(cuts(sentences).size() <= 4);
    const auto wide = repeated("\xE4\xB8\x80\xE4\xBA\x8C\xE3\x80\x82", 1000);
    for (const auto& part : cuts(wide)) {
      TEST_CHECK(part.ends_with("\xE3\x80\x82"));
    }
    const auto line = repeated("Words. ", 40);
    const auto whole = cuts(repeated(line + "\n", 60) + "end");
    TEST_CHECK(whole.size() > 3 && joined(whole, "\n") == repeated(line + "\n", 60) + "end");
    TEST_CHECK(cuts(repeated("\n", 250) + "x").size() == 3);
    // A cut near the start of what fits is not taken when there is one farther on.
    const auto early = "One. " + repeated("word ", 1200);
    TEST_CHECK(cuts(early).front().size() > kMarkdownTextBytes / 2);
  }

  // The places of the parts of one text run on through the lines of its block.
  void placesParts() {
    auto one = block(BlockKind::Paragraph, 4, 4);
    one.text.push_back({.text = repeated("word ", 4000)});
    const auto parts = markdownItems({one, paragraph(6, "after")});
    TEST_CHECK(parts.items.size() > 4);
    for (std::size_t i = 0; i + 1 < parts.items.size(); ++i) {
      TEST_CHECK(parts.items[i].at >= 4 && parts.items[i].at < 5 && parts.items[i].line == 4);
      TEST_CHECK(parts.at(parts.items[i].at) == i && parts.after(i) == parts.items[i + 1].at);
    }
    TEST_CHECK(!parts.after(parts.items.size() - 1) && parts.at(99) == parts.items.size() - 1);
    auto many = one;
    many.lastLine = 103;
    const auto spread = markdownItems({many});
    TEST_CHECK(spread.items[2].line > 30 && spread.items[2].line < 60);
  }

  std::string textOf(const incant::MarkdownText& text, const MarkdownItem& item) {
    const auto label =
        markdownLabel(text, {}, item.text, {.link = rgbHex(0), .quiet = rgbHex(0), .codeBehind = rgbHex(0)});
    std::string out;
    bool tag = false;
    for (const char c : label.markup) {
      tag = tag || c == '<';
      out += tag ? "" : std::string(1, c);
      tag = tag && c != '>';
    }
    return out;
  }

  // Whatever a text is made of, no part of it is more than a limit, and none of it is lost.
  void limitsEveryPart() {
    using S = RunStyle;
    const std::vector<std::string> targets{repeated("a", 200'000), repeated("b", 1500)};
    const auto check = [&](const incant::MarkdownText& text, std::size_t least) {
      auto all = block(BlockKind::Paragraph, 0, 0);
      all.text = text;
      const auto parts = markdownItems({all}).items;
      TEST_CHECK(parts.size() >= least);
      for (const auto& part : parts) {
        const auto label = markdownLabel(
            text, MarkdownTargets(targets), part.text, {.link = rgbHex(0), .quiet = rgbHex(0), .codeBehind = rgbHex(0)}
        );
        TEST_CHECK(label.bytes > 0 && label.bytes <= 3 * kMarkdownTextBytes && label.links.size() <= 200);
        TEST_CHECK(label.markup.size() < 40'000);
      }
      return parts;
    };
    for (const std::size_t n : {2000, 4000}) {
      incant::MarkdownText names(n, {.style = S::kImage, .text = "", .image = 0});
      TEST_CHECK(check(names, n / 40).size() < n);
      names.assign(n, {.style = S::kImage, .text = "", .image = 1});
      (void)check(names, n / 40);
      incant::MarkdownText styles;
      for (std::size_t i = 0; i < n; ++i) {
        styles.push_back({.style = i % 2 == 0 ? S::kStrong : S::kCode, .text = "a"});
      }
      (void)check(styles, n / 200);
      // A long description is a text like any other, and its first words say that it is one of a picture.
      const auto words = repeated("some words ", n);
      const incant::MarkdownText described{{.style = S::kImage, .text = words, .image = 0}};
      const auto parts = check(described, 11 * n / kMarkdownTextBytes);
      std::string all;
      for (const auto& part : parts) {
        all += textOf(described, part);
      }
      TEST_CHECK(all.ends_with(words) && all.size() < words.size() + 20 && all.size() > words.size());
    }
    // Comments count for nothing, and make no part of their own.
    incant::MarkdownText remarks(5000, {.style = S::kHtml, .text = "<!-- no -->"});
    remarks.push_back({.text = "seen"});
    TEST_CHECK(check(remarks, 1).size() == 1);
    // An image without words at the place of a cut is in one part, once.
    incant::MarkdownText cut{{.text = repeated("x", kMarkdownTextBytes)}, {.style = S::kImage, .text = "", .image = 9}};
    std::size_t images = 0;
    for (const auto& part : check(cut, 2)) {
      images += textOf(cut, part).contains("Image") || textOf(cut, part).contains("image") ? 1 : 0;
    }
    TEST_CHECK(images == 1);
  }

  void cutsLongCode() {
    const auto split = [](const std::string& line) {
      auto code = block(BlockKind::Code, 0, 2);
      code.codeLine = 1;
      code.code = {{.text = line, .tokens = {}}, {.text = "b", .tokens = {}}};
      const auto parts = markdownItems({code}).items;
      TEST_CHECK(parts.back().part == 1 && parts.back().line == 2 && parts.back().text.to.byte == 1);
      std::vector<std::string> out;
      std::uint32_t reached = 0;
      for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        const auto& part = parts[i];
        TEST_CHECK(part.kind == Kind::Code && part.part == 0 && part.line == 1 && part.text.from.byte == reached);
        reached = part.text.to.byte;
        out.push_back(line.substr(part.text.from.byte, reached - part.text.from.byte));
      }
      TEST_CHECK(joined(out) == line);
      return out;
    };
    TEST_CHECK(split("").size() == 1 && split("short").size() == 1);
    for (const std::size_t n : {100'000, 200'000}) {
      const auto pieces = split(repeated("x", n));
      TEST_CHECK(pieces.size() == n / kMarkdownCodeBytes);
      for (const auto& piece : split(repeated("a\xE6\x97\xA5", n / 4))) {
        TEST_CHECK(piece.size() <= kMarkdownCodeBytes && (static_cast<unsigned char>(piece[0]) & 0xC0U) != 0x80U);
      }
      // A letter with its marks, and an emoji of several characters, stay whole.
      for (const std::string whole :
           {"e\xCC\x81", "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", "\xE0\xB8\x97\xE0\xB8\xB5\xE0\xB9\x88"}) {
        for (const auto& piece : split("." + repeated(whole, n / whole.size()))) {
          TEST_CHECK(piece.size() % whole.size() == (piece.starts_with('.') ? 1 : 0));
        }
      }
      // Marks without an end are cut all the same.
      TEST_CHECK(split("a" + repeated("\xCC\x81", n / 2)).size() >= n / kMarkdownCodeBytes);
    }
  }

  constexpr MarkdownInks kInks{.link = rgbHex(0x112233), .quiet = rgbHex(0x445566), .codeBehind = rgbHex(0x778899)};

  void writesMarkup() {
    const auto label = [](const incant::MarkdownText& text, const std::vector<std::string>& targets = {}) {
      return markdownLabel(text, MarkdownTargets(targets), markdownPart(text, {}, kMarkdownTextBytes), kInks);
    };
    using S = RunStyle;
    TEST_CHECK(label({{.text = "a <b> & \"c\""}}).markup == "a &lt;b&gt; &amp; &quot;c&quot;");
    TEST_CHECK(
        label({{.style = S::kStrong | S::kEmphasis | S::kStrikethrough, .text = "x"}}).markup
        == "<b><i><s>x</s></i></b>"
    );
    TEST_CHECK(
        label({{.style = S::kCode, .text = "x"}}).markup
        == "<span font_family=\"monospace\" background=\"#778899\">x</span>"
    );
    // A tag is text, and a comment is left out.
    TEST_CHECK(
        label({{.style = S::kHtml, .text = "<br>"}, {.style = S::kHtml, .text = "<!-- no -->\n"}}).markup
        == "<span foreground=\"#445566\">&lt;br&gt;</span>"
    );

    // One link through two runs, by the bytes shown; one that may not be opened is text.
    const std::vector<std::string> targets{"https://a.org", "javascript:x", "img/a%20b.png?raw", ""};
    const auto links = label(
        {{.text = "\xC3\xA9 "},
         {.style = S::kLink, .text = "on"},
         {.style = S::kLink | S::kStrong, .text = "e"},
         {.text = " "},
         {.style = S::kLink, .text = "bad", .link = 1},
         {.style = S::kLink, .text = "far", .link = 9}},
        targets
    );
    TEST_CHECK(
        (links.links
         == std::vector<MarkdownLabel::Link>{{.start = 3, .end = 6, .address = "https://a.org", .columns = 0}})
    );
    TEST_CHECK(links.markup.ends_with("</b> badfar"));

    // An image is words: its description, else the name of its file.
    const auto image = [&](std::string text, std::uint32_t target) {
      return label({{.style = S::kImage, .text = std::move(text), .image = target}}, targets).markup;
    };
    TEST_CHECK(image("Logo", 2).contains("Logo") && !image("Logo", 2).contains("png"));
    TEST_CHECK(image("", 2).contains("a%20b.png") && !image("", 2).contains("raw") && !image("", 2).contains("img"));
    TEST_CHECK(!image("", 3).empty() && image("", 9) == image("", 3));
    // A name is only as long as one can be read, and what an address holds is no name.
    const std::vector<std::string> longs{
        "a/" + repeated("\xC3\xA9", 5000) + ".png", "data:image/png;base64,iVBORw0KGgo", "DATA:,abc",
        "a/" + repeated("\xC3\xA9", 500) + ".png", "a/" + repeated("\xC3\xA9", kMarkdownNameLength)
    };
    const auto named = [&](std::uint32_t target) {
      return label({{.style = S::kImage, .text = "", .image = target}}, longs).markup;
    };
    TEST_CHECK(named(0) == image("", 9) && named(1) == image("", 9) && named(2) == image("", 9));
    TEST_CHECK(named(3).contains(repeated("\xC3\xA9", kMarkdownNameLength) + "\xE2\x80\xA6"));
    TEST_CHECK(named(4).contains(repeated("\xC3\xA9", kMarkdownNameLength) + "<"));
    // A picture that is a link is one by its words.
    const auto badge = label({{.style = S::kLink | S::kImage, .text = "", .link = 0, .image = 2}}, targets);
    TEST_CHECK(badge.links.size() == 1 && badge.links[0].start == 0 && badge.links[0].end > 9);
  }

  // However often a target is used, what it opens is worked out once.
  void worksOutATargetOnce() {
    const MarkdownTargets targets({"https://example.org/a page of the lamp keepers", "docs/a.md"});
    const auto& address = targets.openable(0);
    TEST_CHECK(address == "https://example.org/a%20page%20of%20the%20lamp%20keepers");
    const auto* const letters = address->data();
    TEST_CHECK(!targets.openable(1) && !targets.openable(2) && targets.address(2).empty());
    TEST_CHECK(targets.openable(0)->data() == letters && targets.address(1) == "docs/a.md");
  }

  void takesPartOfAText() {
    const incant::MarkdownText text{
        {.text = "one "}, {.style = RunStyle::kStrong, .text = "two "}, {.style = RunStyle::kImage, .text = "pic"}
    };
    const auto part = [&](MarkdownPlace from, MarkdownPlace to) {
      return markdownLabel(text, {}, {.from = from, .to = to}, kInks).markup;
    };
    TEST_CHECK(part({}, {.run = 1, .byte = 2}) == "one <b>tw</b>");
    TEST_CHECK(part({.run = 1, .byte = 2}, {.run = 2}) == "<b>o </b>");
    // The words that say what it is are in the part the description starts in.
    TEST_CHECK(part({.run = 2}, {.run = 3}) == part({.run = 1, .byte = 4}, {.run = 3}));
    const auto rest = part({.run = 2, .byte = 1}, {.run = 3});
    TEST_CHECK(rest.contains(">ic<") && part({.run = 2}, {.run = 3}).size() > rest.size() + 1);
    // Every word on a line of its own.
    TEST_CHECK(markdownLabel(text, {}, {.to = {.run = 2}}, kInks, true).markup == "one\n<b>two\n</b>");

    const auto length = markdownLength(
        {{.text = "ab \xC3\xA9\xC3\xA9"}, {.style = RunStyle::kStrong, .text = "x y"}}, {.to = {.run = 2}}
    );
    TEST_CHECK(length.all == 8 && length.word == 3);
  }

  void addsWords() {
    MarkdownLabel label;
    addWords(label, "a<", kInks.quiet);
    addLink(label, "go", {.address = {}, .columns = 1}, kInks.link);
    TEST_CHECK(label.bytes == 4 && label.links.size() == 1 && label.markup.contains("a&lt;"));
    TEST_CHECK((label.links[0] == MarkdownLabel::Link{.start = 2, .end = 4, .address = "", .columns = 1}));
  }
} // namespace

int main() {
  splitsBlocks();
  nestsBlocks();
  cutsLongTexts();
  placesParts();
  limitsEveryPart();
  cutsLongCode();
  writesMarkup();
  worksOutATargetOnce();
  takesPartOfAText();
  addsWords();
  std::println("markdown items: all checks passed");
  return 0;
}
