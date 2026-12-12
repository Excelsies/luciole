#include "formats/document_odf.h"
#include "formats/sheet.h"
#include "test_check.h"

#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  using namespace luciole::formats;

  DocumentLimits limitsWith(std::size_t styles, std::size_t bytes, std::size_t lines) {
    DocumentLimits limits;
    limits.maxStyles = styles;
    limits.maxTextBytes = bytes;
    limits.maxLines = lines;
    return limits;
  }
  DocumentLimits styleLimit(std::size_t styles) { return limitsWith(styles, kStyledTextBytes, kStyledTextLines); }
  DocumentLimits byteLimit(std::size_t bytes) { return limitsWith(10'000, bytes, kStyledTextLines); }
  DocumentLimits lineLimit(std::size_t lines) { return limitsWith(10'000, kStyledTextBytes, lines); }

  using Members = std::map<std::string, std::string, std::less<>>;

  constexpr std::string_view kNamespaces = R"(xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" )"
                                           R"(xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" )"
                                           R"(xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0" )"
                                           R"(xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" )"
                                           R"(xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0" )"
                                           R"(xmlns:draw="urn:oasis:names:tc:opendocument:xmlns:drawing:1.0")";

  std::string contentOf(std::string_view automatic, std::string_view body) {
    return std::format(
        R"(<?xml version="1.0" encoding="UTF-8"?><office:document-content {} office:version="1.3">)"
        R"(<office:automatic-styles>{}</office:automatic-styles><office:body><office:text>{}</office:text>)"
        R"(</office:body></office:document-content>)",
        kNamespaces, automatic, body
    );
  }

  Members documentOf(std::string_view body, std::string_view automatic = {}) {
    return {{"content.xml", contentOf(automatic, body)}};
  }

  MemberReader readerOf(const Members& members) {
    return [&members](std::string_view name) -> std::optional<std::string> {
      const auto found = members.find(name);
      return found == members.end() ? std::nullopt : std::optional(found->second);
    };
  }

  StyledDocument read(const Members& members, const DocumentLimits& limits = {}) {
    const auto document = readOdt(readerOf(members), limits);
    TEST_CHECK(document.has_value());
    return *document;
  }

  std::string p(std::string_view inner, std::string_view style = {}) {
    return std::format(
        "<text:p{}>{}</text:p>", style.empty() ? "" : std::format(R"( text:style-name="{}")", style), inner
    );
  }

  std::string text(const StyledBlock& block, std::size_t line = 0) { return joinedText(block.lines.at(line)); }

  std::string textStyle(std::string_view name, std::string_view properties, std::string_view parent = {}) {
    return std::format(
        R"(<style:style style:name="{}" style:family="text"{}><style:text-properties {}/></style:style>)", name,
        parent.empty() ? "" : std::format(R"( style:parent-style-name="{}")", parent), properties
    );
  }

  void readsParagraphsAndSpans() {
    const auto document = read(documentOf(
        p("Plain <text:span text:style-name=\"B\">bold</text:span> and <text:span text:style-name=\"I\">slant"
          "</text:span><text:span text:style-name=\"BI\">both</text:span>"
          "<text:span text:style-name=\"Off\">off</text:span>")
            + p("second"),
        textStyle("B", R"(fo:font-weight="bold")")
            + textStyle("I", R"(fo:font-style="italic")")
            + textStyle("BI", R"(fo:font-weight="700" fo:font-style="oblique")", "B")
            + textStyle("Off", R"(fo:font-weight="normal")", "B")
    ));
    TEST_CHECK(document.blocks.size() == 2 && !document.truncated());
    const auto& runs = document.blocks[0].lines.at(0).runs;
    TEST_CHECK(runs.size() == 6);
    TEST_CHECK(runs[0].text == "Plain " && runs[0].role == StyleRole::Plain);
    TEST_CHECK(runs[1].text == "bold" && runs[1].bold && runs[1].role == StyleRole::Strong);
    TEST_CHECK(runs[2].text == " and " && !runs[2].bold);
    TEST_CHECK(runs[3].text == "slant" && runs[3].italic && !runs[3].bold && runs[3].role == StyleRole::Emphasis);
    TEST_CHECK(runs[4].text == "both" && runs[4].bold && runs[4].italic);
    TEST_CHECK(runs[5].text == "off" && !runs[5].bold && runs[5].role == StyleRole::Plain);
    TEST_CHECK(text(document.blocks[0]) == "Plain bold and slantbothoff");
  }

  void paragraphStylesAndNamedStyles() {
    Members members = documentOf(
        p("Bold paragraph", "Strong") + p("Inherited <text:span text:style-name=\"Auto\">x</text:span>", "Derived")
    );
    members["styles.xml"] = std::format(
        R"(<office:document-styles {}><office:styles>)"
        R"(<style:style style:name="Strong" style:family="paragraph"><style:text-properties fo:font-weight="bold"/></style:style>)"
        R"(<style:style style:name="Derived" style:family="paragraph" style:parent-style-name="Strong"/>)"
        R"(<style:style style:name="Auto" style:family="text"><style:text-properties fo:font-weight="normal"/></style:style>)"
        R"(</office:styles></office:document-styles>)",
        kNamespaces
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.at(0).lines.at(0).runs.at(0).bold);
    const auto& runs = document.blocks.at(1).lines.at(0).runs;
    TEST_CHECK(runs.at(0).bold && runs.at(0).text == "Inherited ");
    TEST_CHECK(!runs.at(1).bold && runs.at(1).text == "x");
  }

  void styleChainsAreBounded() {
    std::string styles;
    for (int i = 0; i < 40; ++i) {
      styles += std::format(
          R"(<style:style style:name="S{0}" style:family="paragraph" style:parent-style-name="S{1}"/>)", i, i + 1
      );
    }
    styles +=
        R"(<style:style style:name="S40" style:family="paragraph"><style:text-properties fo:font-weight="bold"/></style:style>)";
    styles += R"(<style:style style:name="Loop" style:family="paragraph" style:parent-style-name="Loop"/>)";
    const auto document = read(documentOf(p("far", "S0") + p("near", "S35") + p("loop", "Loop"), styles));
    TEST_CHECK(!document.blocks.at(0).lines.at(0).runs.at(0).bold);
    TEST_CHECK(document.blocks.at(1).lines.at(0).runs.at(0).bold);
    TEST_CHECK(!document.blocks.at(2).lines.at(0).runs.at(0).bold);
  }

  void readsHeadings() {
    const auto document = read(documentOf(
        R"(<text:h text:outline-level="1">One</text:h>)"
        R"(<text:h text:outline-level="3">Three</text:h>)"
        R"(<text:h text:outline-level="9">Nine</text:h>)"
        R"(<text:h>NoLevel</text:h>)"
            + p("The title", "Title")
            + p("The subtitle", "Sub")
            + p("body", "Standard"),
        R"(<style:style style:name="Sub" style:family="paragraph" style:parent-style-name="Subtitle"/>)"
    ));
    TEST_CHECK(document.blocks.size() == 7);
    const std::vector<int> levels{1, 3, 6, 1, 1, 2, 0};
    for (std::size_t i = 0; i < levels.size(); ++i) {
      TEST_CHECK(document.blocks[i].heading == levels[i]);
    }
    TEST_CHECK(document.blocks[0].lines.at(0).runs.at(0).role == StyleRole::Heading);
  }

  void readsSpacesTabsAndBreaks() {
    const auto document = read(documentOf(
        p("a<text:s/>b<text:s text:c=\"3\"/>c<text:tab/>d<text:line-break/>e<text:soft-page-break/>f"
          "<text:s text:c=\"99999\"/>")
    ));
    const auto& block = document.blocks.at(0);
    TEST_CHECK(block.lines.size() == 2);
    TEST_CHECK(text(block, 0) == "a b   c\td");
    TEST_CHECK(text(block, 1) == "ef" + std::string(256, ' '));
  }

  void readsLinksAndSkipsWhatIsNotText() {
    const auto document = read(documentOf(
        p("see <text:a xlink:href=\"http://x\">the site</text:a> now"
          "<text:note><text:note-citation>1</text:note-citation><text:note-body><text:p>footnote</text:p>"
          "</text:note-body></text:note>"
          "<office:annotation><text:p>comment</text:p></office:annotation>"
          "<draw:frame><draw:text-box><text:p>in a frame</text:p></draw:text-box></draw:frame> end")
        + "<text:tracked-changes><text:changed-region><text:deletion><text:p>deleted</text:p></text:deletion>"
          "</text:changed-region></text:tracked-changes>"
        + "<draw:custom-shape><text:p>shape</text:p></draw:custom-shape>"
        + p("after")
    ));
    TEST_CHECK(document.blocks.size() == 2);
    TEST_CHECK(text(document.blocks[0]) == "see the site now end");
    TEST_CHECK(document.blocks[0].lines.at(0).runs.at(1).role == StyleRole::Link);
    TEST_CHECK(text(document.blocks[1]) == "after");
  }

  std::string_view listStyles() {
    return R"(<text:list-style style:name="Nums"><text:list-level-style-number text:level="1" text:start-value="3"/>)"
           R"(<text:list-level-style-number text:level="2"/></text:list-style>)"
           R"(<text:list-style style:name="Dots"><text:list-level-style-bullet text:level="1"/>)"
           R"(<text:list-level-style-image text:level="2"/></text:list-style>)";
  }

  void readsLists() {
    const auto document = read(documentOf(
        std::string(R"(<text:list text:style-name="Nums">)")
            + "<text:list-item>"
            + p("three")
            + "</text:list-item>"
            + "<text:list-item>"
            + p("four")
            + "<text:list><text:list-item>"
            + p("one")
            + "</text:list-item><text:list-item>"
            + p("two")
            + "</text:list-item></text:list></text:list-item>"
            + R"(<text:list-item text:start-value="10">)"
            + p("ten")
            + "</text:list-item>"
            + "<text:list-item>"
            + p("eleven")
            + p("same item")
            + "</text:list-item></text:list>"
            + R"(<text:list text:style-name="Dots"><text:list-item>)"
            + p("dot")
            + "<text:list><text:list-item>"
            + p("deep dot")
            + "</text:list-item></text:list></text:list-item></text:list>"
            + R"(<text:list text:style-name="Missing"><text:list-item>)"
            + p("unknown")
            + "</text:list-item></text:list>"
            + "<text:list><text:list-header>"
            + p("header")
            + "</text:list-header></text:list>"
            + p("plain"),
        listStyles()
    ));
    TEST_CHECK(document.blocks.size() == 12);
    const std::vector<std::pair<std::string_view, std::size_t>> expected{{"3.", 1},  {"4.", 1},  {"1.", 2}, {"2.", 2},
                                                                         {"10.", 1}, {"11.", 1}, {"", 1},   {"•", 1},
                                                                         {"•", 2},   {"•", 1},   {"", 1},   {"", 0}};
    for (std::size_t i = 0; i < expected.size(); ++i) {
      TEST_CHECK(document.blocks.at(i).marker == expected[i].first);
      TEST_CHECK(document.blocks.at(i).indent == expected[i].second);
    }
    // A second paragraph of an item has no marker but keeps the indent.
    TEST_CHECK(text(document.blocks[6]) == "same item");
    TEST_CHECK(text(document.blocks[10]) == "header");
  }

  void emptyListItemsKeepTheirMarker() {
    const auto document = read(documentOf(
        std::string("<text:list><text:list-item/><text:list-item><text:list><text:list-item>")
        + p("inner")
        + "</text:list-item></text:list></text:list-item></text:list>"
    ));
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(document.blocks[0].marker == "•" && document.blocks[0].lines.at(0).runs.empty());
    TEST_CHECK(document.blocks[1].marker == "•" && document.blocks[1].lines.at(0).runs.empty());
    TEST_CHECK(document.blocks[2].marker == "•" && document.blocks[2].indent == 2);
  }

  void readsTables() {
    const auto cell = [](std::string_view content, std::string_view attributes = {}) {
      return std::format(
          "<table:table-cell{}{}>{}</table:table-cell>", attributes.empty() ? "" : " ", attributes, content
      );
    };
    const std::string inner = "<table:table><table:table-row>" + cell(p("inner")) + "</table:table-row></table:table>";
    const auto document = read(documentOf(
        p("before")
        + "<table:table><table:table-column/><table:table-header-rows><table:table-row>"
        + cell(p("A1"))
        + cell(p("B1") + p("B1b"))
        + "</table:table-row></table:table-header-rows>"
        + "<table:table-row>"
        + cell(p("wide"), R"(table:number-columns-spanned="2")")
        + "<table:covered-table-cell/>"
        + cell(inner + p("after inner"))
        + "</table:table-row>"
        + "<table:table-row>"
        + cell("", R"(table:number-columns-repeated="3")")
        + "</table:table-row>"
        + "</table:table>"
        + p("after")
    ));
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(text(document.blocks[0]) == "before" && text(document.blocks[2]) == "after");
    const auto& table = document.blocks[1];
    TEST_CHECK(table.kind == BlockKind::Table && table.columns == 3 && table.lines.size() == 9);
    TEST_CHECK(joinedText(table.lines[0]) == "A1" && joinedText(table.lines[1]) == "B1 B1b");
    TEST_CHECK(joinedText(table.lines[2]).empty());
    TEST_CHECK(joinedText(table.lines[3]) == "wide" && joinedText(table.lines[4]).empty());
    TEST_CHECK(joinedText(table.lines[5]) == "inner after inner");
    for (std::size_t i = 6; i < 9; ++i) {
      TEST_CHECK(joinedText(table.lines[i]).empty());
    }
  }

  void wideRepeatsAreCut() {
    const auto document = read(documentOf(
        R"(<table:table><table:table-row><table:table-cell table:number-columns-repeated="1000"/></table:table-row></table:table>)"
    ));
    TEST_CHECK(document.blocks.at(0).columns == kMaxDocumentColumns);
    TEST_CHECK(document.parserCapped);
  }

  std::string numberedStyle(
      std::string_view name, std::string_view format, std::string_view start = {}, std::string_view sync = {}
  ) {
    return std::format(
        R"(<text:list-style style:name="{}"><text:list-level-style-number text:level="1" style:num-format="{}"{}{}/></text:list-style>)",
        name, format, start.empty() ? "" : std::format(R"( text:start-value="{}")", start),
        sync.empty() ? "" : std::format(R"( style:num-letter-sync="{}")", sync)
    );
  }

  void numberFormatsShowAsWritten() {
    const auto markers = [](std::string_view format, std::string_view start, int count, std::string_view sync = {}) {
      std::string items;
      for (int i = 0; i < count; ++i) {
        items += "<text:list-item>" + p("x") + "</text:list-item>";
      }
      const auto document = read(documentOf(
          R"(<text:list text:style-name="N">)" + items + "</text:list>", numberedStyle("N", format, start, sync)
      ));
      std::vector<std::string> out;
      out.reserve(document.blocks.size());
      for (const auto& block : document.blocks) {
        out.push_back(block.marker);
      }
      return out;
    };
    using Markers = std::vector<std::string>;
    TEST_CHECK((markers("1", "", 3) == Markers{"1.", "2.", "3."}));
    TEST_CHECK((markers("a", "", 3) == Markers{"a.", "b.", "c."}));
    TEST_CHECK((markers("A", "26", 2) == Markers{"Z.", "AA."}));
    // Letters count a, b ... z, aa, ab ... unless the level syncs them, which repeats the letter as Word does.
    TEST_CHECK((markers("a", "26", 4) == Markers{"z.", "aa.", "ab.", "ac."}));
    TEST_CHECK((markers("a", "26", 4, "false") == Markers{"z.", "aa.", "ab.", "ac."}));
    TEST_CHECK((markers("a", "26", 4, "true") == Markers{"z.", "aa.", "bb.", "cc."}));
    TEST_CHECK((markers("A", "52", 2, "true") == Markers{"ZZ.", "AAA."}));
    TEST_CHECK((markers("a", "391", 1, "true") == Markers{"391."}));
    TEST_CHECK((markers("i", "", 4) == Markers{"i.", "ii.", "iii.", "iv."}));
    TEST_CHECK((markers("I", "9", 2) == Markers{"IX.", "X."}));
    // Other formats, an empty one, and values a format cannot express are decimal.
    TEST_CHECK((markers("\xD0\x90", "", 2) == Markers{"1.", "2."}));
    TEST_CHECK((markers("", "", 1) == Markers{"1."}));
    TEST_CHECK((markers("I", "3999", 2) == Markers{"MMMCMXCIX.", "4000."}));
    TEST_CHECK((markers("a", "0", 2) == Markers{"0.", "a."}));
  }

  void spacesFollowTheWhiteSpaceRule() {
    const auto document = read(documentOf(
        "<text:p>\n   Hello\n   <text:span>  world </text:span>  !\t\r\n</text:p>\n"
        "<text:p>  a<text:s text:c=\"2\"/>b<text:tab/>c<text:line-break/>\n  d</text:p>\n"
        "<text:h text:outline-level=\"2\">\n    Heading   text\n  </text:h>\n"
        "<text:p> </text:p>"
    ));
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(text(document.blocks[0]) == "Hello world ! ");
    TEST_CHECK(text(document.blocks[1], 0) == "a  b\tc");
    TEST_CHECK(text(document.blocks[1], 1) == "d");
    TEST_CHECK(text(document.blocks[2]) == "Heading text ");
  }

  void stylesOfOtherFamiliesDoNotCollide() {
    const std::string styles =
        R"(<style:style style:name="Same" style:family="paragraph"><style:text-properties fo:font-style="italic"/></style:style>)"
        R"(<style:style style:name="Same" style:family="text"><style:text-properties fo:font-weight="bold"/></style:style>)"
        R"(<style:style style:name="Same" style:family="table-cell"><style:text-properties fo:font-weight="normal" fo:font-style="normal"/></style:style>)"
        R"(<style:style style:name="Same" style:family="graphic"><style:text-properties fo:font-weight="normal" fo:font-style="normal"/></style:style>)";
    const auto document =
        read(documentOf(p("para <text:span text:style-name=\"Same\">span</text:span>", "Same"), styles));
    const auto& runs = document.blocks.at(0).lines.at(0).runs;
    // The paragraph's style is italic, not the table cell's or graphic's, and the span's is the text style's bold.
    TEST_CHECK(runs.size() == 2);
    TEST_CHECK(runs[0].text == "para " && runs[0].italic && !runs[0].bold);
    TEST_CHECK(runs[1].text == "span" && runs[1].bold && runs[1].italic);

    // A parent is looked up in its child's family.
    const std::string chain =
        R"(<style:style style:name="Child" style:family="paragraph" style:parent-style-name="Same"/>)"
        R"(<style:style style:name="Same" style:family="paragraph"><style:text-properties fo:font-weight="bold"/></style:style>)"
        R"(<style:style style:name="Same" style:family="text"><style:text-properties fo:font-weight="normal"/></style:style>)";
    const auto derived = read(documentOf(p("x", "Child"), chain));
    TEST_CHECK(derived.blocks.at(0).lines.at(0).runs.at(0).bold);
  }

  // A document cut at a limit keeps the paragraph or table it was cut in.
  void cutParagraphsAndTablesAreKept() {
    const auto paragraphCut = read(documentOf(p("this is a long paragraph") + p("more")), byteLimit(20));
    TEST_CHECK(paragraphCut.bytesCapped && paragraphCut.blocks.size() == 1);
    TEST_CHECK(text(paragraphCut.blocks[0]) == "this is a long parag");
    const std::string table = "<table:table><table:table-row><table:table-cell>"
        + p("abcdefgh")
        + "</table:table-cell><table:table-cell>"
        + p("ijk")
        + "</table:table-cell></table:table-row></table:table>";
    const auto tableCut = read(documentOf(table + p("after")), byteLimit(5));
    TEST_CHECK(tableCut.bytesCapped && tableCut.blocks.size() == 1);
    TEST_CHECK(tableCut.blocks[0].kind == BlockKind::Table && text(tableCut.blocks[0]) == "abcde");
  }

  void refusesBrokenFiles() {
    const auto error = [](const Members& members) {
      const auto document = readOdt(readerOf(members), {});
      TEST_CHECK(!document.has_value());
      return document.error();
    };
    TEST_CHECK(error({}) == DocumentError::MissingMember);
    TEST_CHECK(error({{"styles.xml", "<a/>"}}) == DocumentError::MissingMember);
    TEST_CHECK(error({{"content.xml", "<office:text><text:p></office:text>"}}) == DocumentError::Xml);
    TEST_CHECK(error({{"content.xml", ""}}) == DocumentError::Xml);
    Members bad = documentOf(p("x"));
    bad["styles.xml"] = "<office:document-styles>";
    TEST_CHECK(error(bad) == DocumentError::Xml);
    TEST_CHECK(read(documentOf(p("x"))).blocks.size() == 1);
  }

  void limitsStopTheRead() {
    DocumentLimits depth;
    depth.xml.maxDepth = 4;
    TEST_CHECK(!readOdt(readerOf(documentOf(p("<text:span>x</text:span>"))), depth).has_value());
    DocumentLimits events;
    events.xml.maxEvents = 12;
    TEST_CHECK(!readOdt(readerOf(documentOf(p("a") + p("b") + p("c") + p("d"))), events).has_value());

    const std::string styles = textStyle("A", R"(fo:font-weight="bold")")
        + textStyle("B", R"(fo:font-weight="bold")")
        + textStyle("C", R"(fo:font-weight="bold")");
    const auto members = documentOf(p("<text:span text:style-name=\"C\">x</text:span>"), styles);
    const auto capped = read(members, styleLimit(2));
    TEST_CHECK(capped.parserCapped && !capped.blocks.at(0).lines.at(0).runs.at(0).bold);
    const auto whole = read(members, styleLimit(3));
    TEST_CHECK(!whole.parserCapped && whole.blocks.at(0).lines.at(0).runs.at(0).bold);
    const auto lists = read(documentOf(p("x"), listStyles()), styleLimit(1));
    TEST_CHECK(lists.parserCapped);

    std::string many;
    for (int i = 0; i < 1000; ++i) {
      many += p("some words here");
    }
    const auto lines = read(documentOf(many), lineLimit(10));
    TEST_CHECK(lines.linesCapped && lines.blocks.size() == 10);
    const auto bytes = read(documentOf(many), byteLimit(100));
    TEST_CHECK(bytes.bytesCapped && bytes.blocks.size() <= 7);
  }
} // namespace

int main() {
  readsParagraphsAndSpans();
  paragraphStylesAndNamedStyles();
  styleChainsAreBounded();
  readsHeadings();
  readsSpacesTabsAndBreaks();
  readsLinksAndSkipsWhatIsNotText();
  readsLists();
  emptyListItemsKeepTheirMarker();
  readsTables();
  wideRepeatsAreCut();
  numberFormatsShowAsWritten();
  spacesFollowTheWhiteSpaceRule();
  stylesOfOtherFamiliesDoNotCollide();
  cutParagraphsAndTablesAreKept();
  refusesBrokenFiles();
  limitsStopTheRead();
  std::println("formats-document-odf: all checks passed");
  return 0;
}
