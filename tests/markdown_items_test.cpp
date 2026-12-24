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

  void cutsLongTexts() {
    const auto cuts = [](const std::string& text) {
      std::vector<std::string> out;
      for (const auto& item : markdownItems({paragraph(0, text)}).items) {
        out.push_back(text.substr(item.from, item.to - item.from));
      }
      return out;
    };
    std::string words;
    for (int i = 0; i < 2000; ++i) {
      words += "word ";
    }
    const auto parts = cuts(words);
    std::string joined;
    for (const auto& part : parts) {
      TEST_CHECK(part.size() <= kMarkdownTextBytes && part.ends_with(' '));
      joined += part;
    }
    TEST_CHECK(parts.size() == 3 && joined == words);
    // Without a blank it is cut between two characters.
    std::string dense;
    for (int i = 0; i < 3000; ++i) {
      dense += "\xC3\xA9";
    }
    TEST_CHECK(cuts("x" + dense).front().size() == kMarkdownTextBytes + 1 && cuts("x" + dense).size() == 2);
    TEST_CHECK(cuts(std::string(250, '\n') + "x").size() == 3);
    TEST_CHECK(cuts("short").size() == 1);
  }

  constexpr MarkdownInks kInks{.link = rgbHex(0x112233), .quiet = rgbHex(0x445566), .codeBehind = rgbHex(0x778899)};

  void writesMarkup() {
    const auto label = [](const incant::MarkdownText& text, const std::vector<std::string>& targets = {}) {
      return markdownLabel(text, targets, 0, markdownBytes(text), kInks);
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
    TEST_CHECK((links.links == std::vector<MarkdownLabel::Link>{{.start = 3, .end = 6, .address = "https://a.org"}}));
    TEST_CHECK(links.markup.ends_with("</b> badfar"));

    // An image is words: its description, else the name of its file.
    const auto image = [&](std::string text, std::uint32_t target) {
      return label({{.style = S::kImage, .text = std::move(text), .image = target}}, targets).markup;
    };
    TEST_CHECK(image("Logo", 2).contains("Logo") && !image("Logo", 2).contains("png"));
    TEST_CHECK(image("", 2).contains("a%20b.png") && !image("", 2).contains("raw") && !image("", 2).contains("img"));
    TEST_CHECK(!image("", 3).empty() && !image("", 9).empty());
    // A picture that is a link is one by its words.
    const auto badge = label({{.style = S::kLink | S::kImage, .text = "", .link = 0, .image = 2}}, targets);
    TEST_CHECK(badge.links.size() == 1 && badge.links[0].start == 0 && badge.links[0].end > 9);
  }

  void takesPartOfAText() {
    const incant::MarkdownText text{
        {.text = "one "}, {.style = RunStyle::kStrong, .text = "two "}, {.style = RunStyle::kImage, .text = "pic"}
    };
    const auto part = [&](std::size_t from, std::size_t to) { return markdownLabel(text, {}, from, to, kInks).markup; };
    TEST_CHECK(part(0, 6) == "one <b>tw</b>" && part(6, 8) == "<b>o </b>");
    // The words of an image are in the part it starts in.
    TEST_CHECK(part(6, 9).contains("pic") && !part(9, 11).contains("pic"));
  }
} // namespace

int main() {
  splitsBlocks();
  nestsBlocks();
  cutsLongTexts();
  writesMarkup();
  takesPartOfAText();
  std::println("markdown items: all checks passed");
  return 0;
}
