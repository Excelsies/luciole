#include "formats/document_word.h"
#include "formats/sheet.h"
#include "test_check.h"

#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <print>
#include <string>
#include <string_view>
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

  constexpr std::string_view kNamespaces = R"(xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" )"
                                           R"(xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006" )"
                                           R"(xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math")";

  std::string wrapped(std::string_view root, std::string_view inner) {
    return std::format(R"(<?xml version="1.0" encoding="UTF-8"?><w:{0} {1}>{2}</w:{0}>)", root, kNamespaces, inner);
  }

  Members documentOf(std::string_view body) {
    return {{"word/document.xml", wrapped("document", std::format("<w:body>{}</w:body>", body))}};
  }

  MemberReader readerOf(const Members& members) {
    return [&members](std::string_view name) -> std::optional<std::string> {
      const auto found = members.find(name);
      return found == members.end() ? std::nullopt : std::optional(found->second);
    };
  }

  StyledDocument read(const Members& members, const DocumentLimits& limits = {}) {
    const auto document = readWord(readerOf(members), limits);
    TEST_CHECK(document.has_value());
    return *document;
  }

  std::string run(std::string_view text, std::string_view properties = {}) {
    return std::format(
        "<w:r>{}<w:t>{}</w:t></w:r>", properties.empty() ? "" : std::format("<w:rPr>{}</w:rPr>", properties), text
    );
  }

  std::string para(std::string_view inner, std::string_view properties = {}) {
    return std::format(
        "<w:p>{}{}</w:p>", properties.empty() ? "" : std::format("<w:pPr>{}</w:pPr>", properties), inner
    );
  }

  std::string style(std::string_view id, std::string_view name, std::string_view based, std::string_view properties) {
    return std::format(
        R"(<w:style w:type="paragraph" w:styleId="{}"><w:name w:val="{}"/>{}<w:pPr>{}</w:pPr></w:style>)", id, name,
        based.empty() ? "" : std::format(R"(<w:basedOn w:val="{}"/>)", based), properties
    );
  }

  std::string text(const StyledBlock& block, std::size_t line = 0) { return joinedText(block.lines.at(line)); }

  void readsParagraphsAndFaces() {
    auto members = documentOf(
        para(
            run("Plain ")
            + run("bold", "<w:b/>")
            + run(" ")
            + run("slant", "<w:i w:val=\"1\"/>")
            + run("both", "<w:b/><w:i/>")
            + run("off", R"(<w:b w:val="0"/><w:i w:val="false"/>)")
        )
        + para(run("second"))
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 2 && !document.truncated());
    const auto& runs = document.blocks[0].lines.at(0).runs;
    TEST_CHECK(runs.size() == 6);
    TEST_CHECK(runs[0].text == "Plain " && runs[0].role == StyleRole::Plain);
    TEST_CHECK(runs[1].text == "bold" && runs[1].bold && !runs[1].italic && runs[1].role == StyleRole::Strong);
    TEST_CHECK(runs[2].text == " " && runs[2].role == StyleRole::Plain);
    TEST_CHECK(runs[3].text == "slant" && runs[3].italic && !runs[3].bold && runs[3].role == StyleRole::Emphasis);
    TEST_CHECK(runs[4].text == "both" && runs[4].bold && runs[4].italic);
    TEST_CHECK(runs[5].text == "off" && !runs[5].bold && !runs[5].italic && runs[5].role == StyleRole::Plain);
    TEST_CHECK(text(document.blocks[0]) == "Plain bold slantbothoff");
    TEST_CHECK(text(document.blocks[1]) == "second");
    TEST_CHECK(document.blocks[1].heading == 0 && document.blocks[1].marker.empty());
  }

  void paragraphMarkPropertiesDoNotStyleText() {
    auto members = documentOf(para(run("x"), "<w:rPr><w:b/><w:i/></w:rPr>"));
    const auto document = read(members);
    const auto& runs = document.blocks.at(0).lines.at(0).runs;
    TEST_CHECK(runs.size() == 1 && !runs[0].bold && !runs[0].italic);
  }

  void readsHeadings() {
    Members members = documentOf(
        para(run("Doc"), R"(<w:pStyle w:val="Title"/>)")
        + para(run("Sub"), R"(<w:pStyle w:val="Subtitle"/>)")
        + para(run("One"), R"(<w:pStyle w:val="Heading1"/>)")
        + para(run("Two"), R"(<w:pStyle w:val="Heading2"/>)")
        + para(run("Seven"), R"(<w:pStyle w:val="Heading7"/>)")
        + para(run("Derived"), R"(<w:pStyle w:val="Custom"/>)")
        + para(run("Outline"), R"(<w:pStyle w:val="Normal"/><w:outlineLvl w:val="2"/>)")
        + para(run("Body"), R"(<w:pStyle w:val="Chapter"/>)")
        + para(run("Plain"), R"(<w:pStyle w:val="Normal"/>)")
        + para(run("NoStyle"))
    );
    members["word/styles.xml"] = wrapped(
        "styles",
        style("Normal", "Normal", "", "")
            + style("Title", "Title", "Normal", "")
            + style("Subtitle", "Subtitle", "Normal", "")
            + style("Heading1", "heading 1", "Normal", "")
            + style("Heading2", "heading 2", "Normal", "")
            + style("Heading7", "heading 7", "Normal", "")
            + style("Custom", "My style", "Heading2", "")
            + style("Chapter", "Chapter", "Normal", R"(<w:outlineLvl w:val="9"/>)")
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 10);
    const std::vector<int> levels{1, 2, 1, 2, 6, 2, 3, 0, 0, 0};
    for (std::size_t i = 0; i < levels.size(); ++i) {
      TEST_CHECK(document.blocks[i].heading == levels[i]);
      TEST_CHECK(
          document.blocks[i].lines.at(0).runs.at(0).role == (levels[i] > 0 ? StyleRole::Heading : StyleRole::Plain)
      );
    }
  }

  void headingsFromStyleIdsWithoutStyles() {
    const auto document = read(documentOf(
        para(run("A"), R"(<w:pStyle w:val="Heading3"/>)") + para(run("B"), R"(<w:pStyle w:val="ListParagraph"/>)")
    ));
    TEST_CHECK(document.blocks.at(0).heading == 3 && document.blocks.at(1).heading == 0);
  }

  void styleChainsAreBounded() {
    // A style that is its own ancestor and a chain longer than the bound both end.
    std::string styles = style("Loop", "Loop", "Loop", "") + style("A", "A", "B", "") + style("B", "B", "A", "");
    std::string chain;
    for (int i = 0; i < 40; ++i) {
      chain += style(std::format("S{}", i), std::format("S{}", i), std::format("S{}", i + 1), "");
    }
    chain += style("S40", "heading 1", "", "");
    Members members = documentOf(
        para(run("x"), R"(<w:pStyle w:val="Loop"/>)")
        + para(run("y"), R"(<w:pStyle w:val="A"/>)")
        + para(run("z"), R"(<w:pStyle w:val="S0"/>)")
        + para(run("w"), R"(<w:pStyle w:val="S30"/>)")
    );
    members["word/styles.xml"] = wrapped("styles", styles + chain);
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 4);
    // S0 is 40 steps from the heading, past the bound; S30 is 10 steps.
    TEST_CHECK(document.blocks[0].heading == 0 && document.blocks[1].heading == 0);
    TEST_CHECK(document.blocks[2].heading == 0 && document.blocks[3].heading == 1);
  }

  std::string numbered(std::string_view text, std::string_view numId, int level, std::string_view style = {}) {
    return para(
        run(text),
        std::format(
            R"({}<w:numPr><w:ilvl w:val="{}"/><w:numId w:val="{}"/></w:numPr>)",
            style.empty() ? "" : std::format(R"(<w:pStyle w:val="{}"/>)", style), level, numId
        )
    );
  }

  std::string levelDef(int level, std::string_view format, int start = 1) {
    return std::format(
        R"(<w:lvl w:ilvl="{}"><w:start w:val="{}"/><w:numFmt w:val="{}"/></w:lvl>)", level, start, format
    );
  }

  void readsLists() {
    Members members = documentOf(
        numbered("bullet", "1", 0)
        + numbered("nested bullet", "1", 1)
        + numbered("first", "2", 0)
        + numbered("one", "2", 1)
        + numbered("two", "2", 1)
        + numbered("second", "2", 0)
        + numbered("again", "2", 1)
        + numbered("quiet", "3", 0)
        + numbered("other", "4", 0)
        + numbered("unknown", "99", 0)
        + numbered("none", "0", 0)
        + para(run("plain"))
    );
    members["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0">)"
            + levelDef(0, "bullet")
            + levelDef(1, "bullet")
            + "</w:abstractNum>"
            + R"(<w:abstractNum w:abstractNumId="1">)"
            + levelDef(0, "decimal")
            + levelDef(1, "lowerLetter")
            + "</w:abstractNum>"
            + R"(<w:abstractNum w:abstractNumId="2">)"
            + levelDef(0, "none")
            + "</w:abstractNum>"
            + R"(<w:abstractNum w:abstractNumId="3">)"
            + levelDef(0, "decimal", 5)
            + "</w:abstractNum>"
            + R"(<w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
            + R"(<w:num w:numId="2"><w:abstractNumId w:val="1"/></w:num>)"
            + R"(<w:num w:numId="3"><w:abstractNumId w:val="2"/></w:num>)"
            + R"(<w:num w:numId="4"><w:abstractNumId w:val="3"/></w:num>)"
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 12);
    const auto marker = [&](std::size_t i) { return document.blocks.at(i).marker; };
    const auto indent = [&](std::size_t i) { return document.blocks.at(i).indent; };
    TEST_CHECK(marker(0) == "•" && indent(0) == 1);
    TEST_CHECK(marker(1) == "•" && indent(1) == 2);
    TEST_CHECK(marker(2) == "1." && indent(2) == 1);
    TEST_CHECK(marker(3) == "a." && indent(3) == 2);
    TEST_CHECK(marker(4) == "b." && indent(4) == 2);
    TEST_CHECK(marker(5) == "2." && indent(5) == 1);
    TEST_CHECK(marker(6) == "a." && indent(6) == 2); // the level below a new item starts again
    TEST_CHECK(marker(7).empty() && indent(7) == 1);
    TEST_CHECK(marker(8) == "5.");
    // A list the numbering lacks, and numId 0, are ordinary paragraphs.
    TEST_CHECK(marker(9).empty() && indent(9) == 0 && marker(10).empty() && indent(10) == 0);
    TEST_CHECK(marker(11).empty() && indent(11) == 0);
  }

  void listsWithoutNumberingPartAreParagraphs() {
    const auto document = read(documentOf(numbered("a", "1", 0)));
    TEST_CHECK(document.blocks.at(0).marker.empty() && document.blocks.at(0).indent == 0);
  }

  void listsFromStyles() {
    // The paragraphs name no list of their own: the style's applies, at the style's level unless they give one.
    Members members;
    members["word/document.xml"] = wrapped(
        "document",
        "<w:body>"
            + para(run("item"), R"(<w:pStyle w:val="ListBullet"/>)")
            + para(run("deep"), R"(<w:pStyle w:val="ListBullet"/><w:numPr><w:ilvl w:val="1"/></w:numPr>)")
            + para(run("off"), R"(<w:pStyle w:val="ListBullet"/><w:numPr><w:numId w:val="0"/></w:numPr>)")
            + "</w:body>"
    );
    members["word/styles.xml"] = wrapped(
        "styles",
        style("ListBullet", "List Bullet", "", R"(<w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr>)")
    );
    members["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0">)"
            + levelDef(0, "bullet")
            + "</w:abstractNum>"
            + R"(<w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(document.blocks[0].marker == "•" && document.blocks[0].indent == 1);
    TEST_CHECK(document.blocks[1].marker == "•" && document.blocks[1].indent == 2);
    TEST_CHECK(document.blocks[2].marker.empty() && document.blocks[2].indent == 0);
  }

  void emptyListItemsKeepTheirMarker() {
    Members members =
        documentOf(para("", R"(<w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr>)") + para("") + para(""));
    members["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0">)"
            + levelDef(0, "bullet")
            + R"(</w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 1);
    TEST_CHECK(document.blocks[0].marker == "•" && document.blocks[0].lines.at(0).runs.empty());
  }

  void deepListsAreMarked() {
    Members members = documentOf(numbered("deep", "1", 8));
    members["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0">)"
            + levelDef(8, "bullet")
            + R"(</w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.at(0).indent == 8);
    TEST_CHECK(document.parserCapped);
  }

  void readsBreaksAndTabs() {
    const auto document = read(documentOf(para(
        run("a")
        + "<w:r><w:t>b</w:t><w:br/><w:t>c</w:t><w:tab/><w:t>d</w:t><w:cr/><w:t>e</w:t>"
        + R"(<w:br w:type="page"/><w:t>f</w:t><w:noBreakHyphen/><w:t>g</w:t><w:lastRenderedPageBreak/></w:r>)"
    )));
    const auto& block = document.blocks.at(0);
    TEST_CHECK(block.lines.size() == 3);
    TEST_CHECK(text(block, 0) == "ab");
    TEST_CHECK(text(block, 1) == "c\td");
    TEST_CHECK(text(block, 2) == "ef-g");
  }

  void readsHyperlinksAndSkipsWhatIsNotText() {
    const auto document = read(documentOf(para(
        run("see ")
        + "<w:hyperlink r:id=\"rId9\">"
        + run("the site")
        + "</w:hyperlink>"
        + run(" now")
        + "<w:ins>"
        + run(" added")
        + "</w:ins><w:del><w:r><w:delText>gone</w:delText></w:r></w:del>"
        + R"(<w:r><w:instrText> HYPERLINK "x" </w:instrText></w:r>)"
        + "<w:r><w:drawing><wp:inline><w:p><w:r><w:t>in a picture</w:t></w:r></w:p></wp:inline></w:drawing></w:r>"
        + "<w:r><w:pict><w:t>legacy</w:t></w:pict></w:r>"
        + "<mc:AlternateContent><mc:Choice><w:r><w:t>choice</w:t></w:r></mc:Choice><mc:Fallback><w:r><w:t>fallback</"
          "w:t></w:r></mc:Fallback></mc:AlternateContent>"
        + "<w:sdt><w:sdtPr><w:alias w:val=\"x\"/></w:sdtPr><w:sdtContent>"
        + run(" control")
        + "</w:sdtContent></w:sdt>"
        + "<w:fldSimple w:instr=\"PAGE\">"
        + run(" 1")
        + "</w:fldSimple>"
    )));
    const auto& runs = document.blocks.at(0).lines.at(0).runs;
    TEST_CHECK(text(document.blocks.at(0)) == "see the site now addedchoice control 1");
    TEST_CHECK(runs.at(1).text == "the site" && runs.at(1).role == StyleRole::Link);
    TEST_CHECK(runs.at(2).role == StyleRole::Plain);
  }

  void readsTables() {
    const auto cell = [](std::string_view content, std::string_view properties = {}) {
      return std::format(
          "<w:tc>{}{}</w:tc>", properties.empty() ? "" : std::format("<w:tcPr>{}</w:tcPr>", properties), content
      );
    };
    const std::string inner = "<w:tbl><w:tr>" + cell(para(run("inner"))) + "</w:tr></w:tbl>";
    const auto document = read(documentOf(
        para(run("before"))
        + "<w:tbl><w:tblPr/><w:tblGrid/>"
        + "<w:tr>"
        + cell(para(run("A1")))
        + cell(para(run("B1", "<w:b/>")) + para(run("B1b")))
        + "</w:tr>"
        + "<w:tr>"
        + cell(para(run("wide")), R"(<w:gridSpan w:val="2"/>)")
        + "<w:tc>"
        + inner
        + para(run("after inner"))
        + "</w:tc>"
        + "</w:tr></w:tbl>"
        + para(run("after"))
    ));
    TEST_CHECK(document.blocks.size() == 3);
    TEST_CHECK(text(document.blocks[0]) == "before" && text(document.blocks[2]) == "after");
    const auto& table = document.blocks[1];
    TEST_CHECK(table.kind == BlockKind::Table && table.columns == 3 && table.lines.size() == 6);
    TEST_CHECK(joinedText(table.lines[0]) == "A1");
    TEST_CHECK(joinedText(table.lines[1]) == "B1 B1b");
    TEST_CHECK(table.lines[1].runs.at(0).bold);
    TEST_CHECK(joinedText(table.lines[2]).empty());
    TEST_CHECK(joinedText(table.lines[3]) == "wide");
    TEST_CHECK(joinedText(table.lines[4]).empty());
    TEST_CHECK(joinedText(table.lines[5]) == "inner after inner");
  }

  void aTableInsideAParagraphEndsIt() {
    const auto document = read(documentOf(
        "<w:p>"
        + run("lead")
        + "<w:tbl><w:tr><w:tc>"
        + para(run("cell"))
        + "</w:tc></w:tr></w:tbl>"
        + run("tail")
        + "</w:p>"
    ));
    TEST_CHECK(document.blocks.size() >= 2);
    TEST_CHECK(text(document.blocks.at(0)) == "lead");
    TEST_CHECK(document.blocks.at(1).kind == BlockKind::Table);
  }

  void refusesBrokenFiles() {
    const auto error = [](const Members& members, const DocumentLimits& limits = {}) {
      const auto document = readWord(readerOf(members), limits);
      TEST_CHECK(!document.has_value());
      return document.error();
    };
    TEST_CHECK(error({}) == DocumentError::MissingMember);
    TEST_CHECK(error({{"word/styles.xml", wrapped("styles", "")}}) == DocumentError::MissingMember);
    TEST_CHECK(error({{"word/document.xml", "<w:document><w:body><w:p></w:body></w:document>"}}) == DocumentError::Xml);
    TEST_CHECK(error({{"word/document.xml", ""}}) == DocumentError::Xml);
    auto bad = documentOf(para(run("x")));
    bad["word/styles.xml"] = "<w:styles><w:style>";
    TEST_CHECK(error(bad) == DocumentError::Xml);
    bad = documentOf(para(run("x")));
    bad["word/numbering.xml"] = "<w:numbering></w:oops>";
    TEST_CHECK(error(bad) == DocumentError::Xml);
    // A document without styles or numbering reads.
    TEST_CHECK(read(documentOf(para(run("x")))).blocks.size() == 1);
  }

  void limitsStopTheRead() {
    // XML limits of each part come from the document limits.
    DocumentLimits depth;
    depth.xml.maxDepth = 4;
    const auto deep = documentOf("<w:p><w:r><w:t>x</w:t></w:r></w:p>");
    const auto tooDeep = readWord(readerOf(deep), depth);
    TEST_CHECK(!tooDeep.has_value() && tooDeep.error() == DocumentError::Xml);
    DocumentLimits events;
    events.xml.maxEvents = 10;
    TEST_CHECK(!readWord(readerOf(documentOf(para(run("a")) + para(run("b")) + para(run("c")))), events).has_value());

    // Styles past the limit are left out, and the document says so.
    Members members = documentOf(para(run("x"), R"(<w:pStyle w:val="Late"/>)"));
    members["word/styles.xml"] =
        wrapped("styles", style("A", "A", "", "") + style("B", "B", "", "") + style("Late", "heading 1", "", ""));
    const auto capped = read(members, styleLimit(2));
    TEST_CHECK(capped.parserCapped && capped.blocks.at(0).heading == 0);
    const auto whole = read(members, styleLimit(3));
    TEST_CHECK(!whole.parserCapped && whole.blocks.at(0).heading == 1);

    // Numbering entries past the limit likewise.
    Members lists = documentOf(numbered("a", "1", 0));
    lists["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0"><w:lvl w:ilvl="0"><w:numFmt w:val="bullet"/></w:lvl></w:abstractNum>)"
        R"(<w:abstractNum w:abstractNumId="1"/><w:abstractNum w:abstractNumId="2"/>)"
        R"(<w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
    );
    TEST_CHECK(read(lists, styleLimit(2)).parserCapped);
    TEST_CHECK(!read(lists, styleLimit(10)).parserCapped);

    // Text, lines and the stop: a read ends as soon as something is left out.
    std::string many;
    for (int i = 0; i < 1000; ++i) {
      many += para(run("some words here"));
    }
    const auto lines = read(documentOf(many), lineLimit(10));
    TEST_CHECK(lines.linesCapped && lines.blocks.size() == 10);
    const auto bytes = read(documentOf(many), byteLimit(100));
    TEST_CHECK(bytes.bytesCapped && bytes.blocks.size() <= 7);
    TEST_CHECK(!read(documentOf(para(run("short"))), byteLimit(5)).truncated());
  }

  std::string numberingWith(std::string_view abstracts, std::string_view nums) {
    return wrapped("numbering", std::string(abstracts) + std::string(nums));
  }

  std::string abstractList(int id, std::string_view levels) {
    return std::format(R"(<w:abstractNum w:abstractNumId="{}">{}</w:abstractNum>)", id, levels);
  }

  std::string num(int id, int abstractId, std::string_view overrides = {}) {
    return std::format(R"(<w:num w:numId="{}"><w:abstractNumId w:val="{}"/>{}</w:num>)", id, abstractId, overrides);
  }

  std::vector<std::string> markersOf(const StyledDocument& document) {
    std::vector<std::string> out;
    out.reserve(document.blocks.size());
    for (const auto& block : document.blocks) {
      out.push_back(block.marker);
    }
    return out;
  }

  using Markers = std::vector<std::string>;

  void listsSharingAnAbstractListContinueItsCount() {
    Members members = documentOf(
        numbered("a", "1", 0)
        + numbered("b", "1", 0)
        + numbered("c", "2", 0)
        + numbered("d", "2", 0)
        + numbered("e", "1", 0)
    );
    members["word/numbering.xml"] = numberingWith(abstractList(0, levelDef(0, "decimal")), num(1, 0) + num(2, 0));
    TEST_CHECK((markersOf(read(members)) == Markers{"1.", "2.", "3.", "4.", "5."}));
  }

  void startOverrideRestartsALevel() {
    Members members = documentOf(
        numbered("a", "1", 0)
        + numbered("b", "1", 0)
        + numbered("c", "2", 0)
        + numbered("d", "2", 0)
        + numbered("e", "1", 0)
    );
    members["word/numbering.xml"] = numberingWith(
        abstractList(0, levelDef(0, "decimal")),
        num(1, 0) + num(2, 0, R"(<w:lvlOverride w:ilvl="0"><w:startOverride w:val="7"/></w:lvlOverride>)")
    );
    // The restart applies to the first item of the list that asks for it; the items that follow carry on.
    TEST_CHECK((markersOf(read(members)) == Markers{"1.", "2.", "7.", "8.", "9."}));

    // An override of another level leaves this one alone, and a restart of a deeper level starts it there.
    Members deeper =
        documentOf(numbered("a", "1", 0) + numbered("b", "1", 1) + numbered("c", "2", 0) + numbered("d", "2", 1));
    deeper["word/numbering.xml"] = numberingWith(
        abstractList(0, levelDef(0, "decimal") + levelDef(1, "decimal")),
        num(1, 0) + num(2, 0, R"(<w:lvlOverride w:ilvl="1"><w:startOverride w:val="4"/></w:lvlOverride>)")
    );
    TEST_CHECK((markersOf(read(deeper)) == Markers{"1.", "1.", "2.", "4."}));
  }

  void distinctAbstractListsAreIndependent() {
    Members members =
        documentOf(numbered("a", "1", 0) + numbered("b", "2", 0) + numbered("c", "1", 0) + numbered("d", "2", 0));
    members["word/numbering.xml"] = numberingWith(
        abstractList(0, levelDef(0, "decimal")) + abstractList(1, levelDef(0, "decimal", 10)), num(1, 0) + num(2, 1)
    );
    TEST_CHECK((markersOf(read(members)) == Markers{"1.", "10.", "2.", "11."}));
  }

  void numberFormatsShowAsWritten() {
    const auto markers = [](std::string_view format, int start, int count) {
      std::string items;
      for (int i = 0; i < count; ++i) {
        items += numbered("x", "1", 0);
      }
      Members members = documentOf(items);
      members["word/numbering.xml"] = numberingWith(abstractList(0, levelDef(0, format, start)), num(1, 0));
      return markersOf(read(members));
    };
    TEST_CHECK((markers("decimal", 1, 3) == Markers{"1.", "2.", "3."}));
    TEST_CHECK((markers("lowerLetter", 1, 3) == Markers{"a.", "b.", "c."}));
    TEST_CHECK((markers("upperLetter", 25, 4) == Markers{"Y.", "Z.", "AA.", "BB."}));
    // Word repeats the letter past z, and a count too long for a marker is decimal.
    TEST_CHECK((markers("lowerLetter", 26, 4) == Markers{"z.", "aa.", "bb.", "cc."}));
    TEST_CHECK((markers("lowerLetter", 52, 2) == Markers{"zz.", "aaa."}));
    TEST_CHECK((markers("lowerLetter", 391, 1) == Markers{"391."}));
    TEST_CHECK((markers("lowerRoman", 1, 4) == Markers{"i.", "ii.", "iii.", "iv."}));
    TEST_CHECK((markers("upperRoman", 8, 3) == Markers{"VIII.", "IX.", "X."}));
    // Other formats and values a format cannot express are decimal.
    TEST_CHECK((markers("decimalZero", 1, 2) == Markers{"1.", "2."}));
    TEST_CHECK((markers("ordinal", 3, 1) == Markers{"3."}));
    TEST_CHECK((markers("lowerRoman", 3998, 3) == Markers{"mmmcmxcviii.", "mmmcmxcix.", "4000."}));
    TEST_CHECK((markers("lowerLetter", 0, 2) == Markers{"0.", "a."}));
    TEST_CHECK((markers("bullet", 1, 2) == Markers{"•", "•"}));
    TEST_CHECK((markers("none", 1, 2) == Markers{"", ""}));
  }

  void anyNamespacePrefixReads() {
    const std::string document =
        R"(<x:document xmlns:x="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><x:body>)"
        R"(<x:p><x:pPr><x:pStyle x:val="Heading1"/></x:pPr><x:r><x:rPr><x:b/></x:rPr><x:t>Title</x:t></x:r></x:p>)"
        R"(<x:tbl><x:tr><x:tc><x:p><x:r><x:t>cell</x:t></x:r></x:p></x:tc></x:tr></x:tbl>)"
        R"(</x:body></x:document>)";
    Members members{{"word/document.xml", document}};
    const auto read1 = read(members);
    TEST_CHECK(read1.blocks.size() == 2);
    TEST_CHECK(read1.blocks[0].heading == 1 && read1.blocks[0].lines.at(0).runs.at(0).bold);
    TEST_CHECK(read1.blocks[1].kind == BlockKind::Table && text(read1.blocks[1]) == "cell");
  }

  // A document cut at a limit keeps the paragraph or table it was cut in.
  void cutParagraphsAndTablesAreKept() {
    const auto paragraphCut =
        read(documentOf(para(run("this is a long paragraph")) + para(run("more"))), byteLimit(20));
    TEST_CHECK(paragraphCut.bytesCapped && paragraphCut.blocks.size() == 1);
    TEST_CHECK(text(paragraphCut.blocks[0]) == "this is a long parag");
    const std::string table =
        "<w:tbl><w:tr><w:tc>" + para(run("abcdefgh")) + "</w:tc><w:tc>" + para(run("ijk")) + "</w:tc></w:tr></w:tbl>";
    const auto tableCut = read(documentOf(table + para(run("after"))), byteLimit(5));
    TEST_CHECK(tableCut.bytesCapped && tableCut.blocks.size() == 1);
    TEST_CHECK(tableCut.blocks[0].kind == BlockKind::Table && text(tableCut.blocks[0]) == "abcde");
  }

  void readsAGoogleDocsExport() {
    Members members = documentOf(
        para(run("Report"), R"(<w:pStyle w:val="Title"/><w:rPr><w:b/></w:rPr>)")
        + para(
            run("Intro", "<w:b/>") + run(" text with ") + run("italics", "<w:i/>"), R"(<w:pStyle w:val="Heading1"/>)"
        )
        + numbered("first point", "1", 0, "ListParagraph")
        + numbered("second point", "1", 0, "ListParagraph")
        + "<w:sectPr><w:pgSz w:w=\"12240\"/></w:sectPr>"
    );
    members["word/styles.xml"] = wrapped(
        "styles",
        R"(<w:docDefaults><w:pPrDefault><w:pPr><w:outlineLvl w:val="0"/></w:pPr></w:pPrDefault></w:docDefaults>)"
            + style("Title", "Title", "", "")
            + style("Heading1", "heading 1", "", "")
            + style("ListParagraph", "List Paragraph", "", "")
    );
    members["word/numbering.xml"] = wrapped(
        "numbering",
        R"(<w:abstractNum w:abstractNumId="0">)"
            + levelDef(0, "decimal")
            + R"(</w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>)"
    );
    const auto document = read(members);
    TEST_CHECK(document.blocks.size() == 4 && !document.truncated());
    TEST_CHECK(document.blocks[0].heading == 1 && text(document.blocks[0]) == "Report");
    TEST_CHECK(document.blocks[1].heading == 1 && text(document.blocks[1]) == "Intro text with italics");
    TEST_CHECK(document.blocks[2].marker == "1." && document.blocks[3].marker == "2.");
  }
} // namespace

int main() {
  readsParagraphsAndFaces();
  paragraphMarkPropertiesDoNotStyleText();
  readsHeadings();
  headingsFromStyleIdsWithoutStyles();
  styleChainsAreBounded();
  readsLists();
  listsWithoutNumberingPartAreParagraphs();
  listsFromStyles();
  emptyListItemsKeepTheirMarker();
  deepListsAreMarked();
  readsBreaksAndTabs();
  readsHyperlinksAndSkipsWhatIsNotText();
  readsTables();
  aTableInsideAParagraphEndsIt();
  refusesBrokenFiles();
  limitsStopTheRead();
  listsSharingAnAbstractListContinueItsCount();
  startOverrideRestartsALevel();
  distinctAbstractListsAreIndependent();
  numberFormatsShowAsWritten();
  anyNamespacePrefixReads();
  cutParagraphsAndTablesAreKept();
  readsAGoogleDocsExport();
  std::println("formats-document-word: all checks passed");
  return 0;
}
