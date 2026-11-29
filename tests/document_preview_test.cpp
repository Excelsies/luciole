#include "formats/document_text.h"
#include "fs/cancel_token.h"
#include "fs/location.h"
#include "table_fixture.h"
#include "test_check.h"
#include "thumbnails/document_loader.h"
#include "thumbnails/document_preview.h"

#include <algorithm>
#include <archive.h>
#include <archive_entry.h>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gio/gio.h>
#include <optional>
#include <print>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
  using namespace luciole;
  using namespace luciole::test::table;
  using formats::BlockKind;
  using formats::StyledDocument;
  using formats::StyleRole;

  constexpr std::string_view kWordNamespace =
      R"(xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main")";

  std::string wordDocument(std::string_view body) {
    return std::format(R"(<w:document {}><w:body>{}</w:body></w:document>)", kWordNamespace, body);
  }

  std::string paragraph(std::string_view text, std::string_view properties = {}) {
    return std::format(
        "<w:p>{}<w:r><w:t>{}</w:t></w:r></w:p>", properties.empty() ? "" : std::format("<w:pPr>{}</w:pPr>", properties),
        text
    );
  }

  std::vector<ZipMember> docxMembers(std::string_view body, std::string_view styles = {}) {
    std::vector<ZipMember> members{
        {"[Content_Types].xml", "<Types/>"},
        {"word/document.xml", wordDocument(body)},
        {"word/media/", ""},
        {"word/media/image1.png", std::string(4096, '\x89')},
    };
    if (!styles.empty()) {
      members.emplace_back("word/styles.xml", std::string(styles));
    }
    return members;
  }

  std::vector<ZipMember> odtMembers(std::string_view body) {
    return {
        {"mimetype", "application/vnd.oasis.opendocument.text"},
        {"content.xml",
         std::format(
             R"(<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" )"
             R"(xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"><office:body><office:text>{})"
             R"(</office:text></office:body></office:document-content>)",
             body
         )},
    };
  }

  std::string text(const StyledDocument& document, std::size_t block, std::size_t line = 0) {
    return formats::joinedText(document.blocks.at(block).lines.at(line));
  }

  formats::StyledRun
  run(std::string_view value, StyleRole role = StyleRole::Plain, bool italic = false, bool bold = false) {
    formats::StyledRun made;
    made.text = std::string(value);
    made.role = role;
    made.italic = italic;
    made.bold = bold;
    return made;
  }

  formats::StyledLine line(std::vector<formats::StyledRun> runs, bool continues = false) {
    formats::StyledLine made;
    made.runs = std::move(runs);
    made.continues = continues;
    return made;
  }

  // A document with a heading, a list item, a table and every style, flags set.
  StyledDocument sample() {
    StyledDocument document;
    formats::StyledBlock heading;
    heading.heading = 2;
    heading.lines.push_back(line({run("Title", StyleRole::Heading, false, true)}));
    formats::StyledBlock item;
    item.indent = 3;
    item.marker = "4.";
    item.lines.push_back(line(
        {run("plain "), run("slant", StyleRole::Emphasis, true, false), run("both", StyleRole::Strong, true, true),
         run("site", StyleRole::Link)}
    ));
    item.lines.push_back(line({run("second line")}, true));
    formats::StyledBlock grid;
    grid.kind = BlockKind::Table;
    grid.columns = 2;
    grid.alignments.assign(2, formats::CellAlign::Start);
    grid.lines.push_back(line({run("a")}));
    grid.lines.push_back(line({}));
    document.blocks = {heading, item, grid};
    document.bytesCapped = true;
    document.parserCapped = true;
    return document;
  }

  void classifiesFiles() {
    constexpr std::string_view kWord = "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    TEST_CHECK(documentFormat("a.docx", kWord) == DocumentFormat::Word);
    TEST_CHECK(documentFormat("a.bin", kWord) == DocumentFormat::Word);
    for (const auto* name : {"a.docx", "A.DOCX", "a.docm", "a.dotx", "a.dotm", "Report.Docx"}) {
      TEST_CHECK(documentFormat(name, "application/octet-stream") == DocumentFormat::Word);
      TEST_CHECK(documentFormat(name, "") == DocumentFormat::Word);
    }
    for (const auto* name : {"a.odt", "a.ott", "a.ODT"}) {
      TEST_CHECK(documentFormat(name, "application/zip") == DocumentFormat::OpenDocument);
    }
    for (const auto* type :
         {"application/vnd.ms-word.document.macroEnabled.12", "application/vnd.ms-word.template.macroEnabled.12",
          "application/vnd.openxmlformats-officedocument.wordprocessingml.template"}) {
      TEST_CHECK(documentFormat("x", type) == DocumentFormat::Word);
    }
    TEST_CHECK(documentFormat("x", "application/vnd.oasis.opendocument.text") == DocumentFormat::OpenDocument);
    TEST_CHECK(documentFormat("x", "application/vnd.oasis.opendocument.text-template") == DocumentFormat::OpenDocument);
    // Presentations, spreadsheets, old Word files, RTF, and names that only contain the suffix are not documents.
    for (const auto* name :
         {"a.odp", "a.ods", "a.xlsx", "a.pptx", "a.doc", "a.rtf", "a.docx.txt", "docx", ".docx", "a.odt.zip"}) {
      TEST_CHECK(!documentFormat(name, "application/octet-stream").has_value());
    }
    TEST_CHECK(!documentFormat("a.pdf", "application/vnd.oasis.opendocument.presentation").has_value());
    TEST_CHECK(!documentFormat("a.txt", "text/plain").has_value());
  }

  void failureSentences() {
    TEST_CHECK(documentFailureMessage(DocumentFailure::Unreadable) == "This document could not be read.");
    TEST_CHECK(documentFailureMessage(DocumentFailure::TooLarge) == "This document is too large to preview.");
    TEST_CHECK(documentFailureMessage(DocumentFailure::Empty) == "This document file is empty.");
    TEST_CHECK(
        documentFailureMessage(DocumentFailure::Protected)
        == "This document is password protected, so its text is not shown."
    );
    TEST_CHECK(
        documentFailureMessage(DocumentFailure::PrivateKey) == "This file holds a private key, so it is not shown."
    );
    TEST_CHECK(documentFailureMessage(DocumentFailure::NotLocal) == "Only local files are shown as documents.");
    TEST_CHECK(documentFailureMessage(DocumentFailure::Cancelled) == "Reading was cancelled.");
  }

  void roundTrips() {
    const auto document = sample();
    const auto decoded = decodeDocumentResult(encodeDocument(document));
    TEST_CHECK(decoded.has_value());
    TEST_CHECK(decoded->blocks.size() == 3);
    TEST_CHECK(decoded->bytesCapped && decoded->parserCapped && !decoded->linesCapped && !decoded->widthCapped);
    const auto& heading = decoded->blocks[0];
    TEST_CHECK(heading.kind == BlockKind::Prose && heading.heading == 2 && heading.indent == 0);
    TEST_CHECK(heading.lines.at(0).runs.at(0).role == StyleRole::Heading && heading.lines.at(0).runs.at(0).bold);
    const auto& item = decoded->blocks[1];
    TEST_CHECK(item.indent == 3 && item.marker == "4." && item.lines.size() == 2);
    TEST_CHECK(item.lines[0].runs.size() == 4 && !item.lines[0].continues && item.lines[1].continues);
    TEST_CHECK(item.lines[0].runs[1].italic && !item.lines[0].runs[1].bold);
    TEST_CHECK(item.lines[0].runs[2].italic && item.lines[0].runs[2].bold);
    TEST_CHECK(item.lines[0].runs[3].role == StyleRole::Link);
    const auto& table = decoded->blocks[2];
    TEST_CHECK(table.kind == BlockKind::Table && table.columns == 2 && table.alignments.size() == 2);
    TEST_CHECK(table.lines.size() == 2 && table.lines[1].runs.empty());
    for (const auto failure : {DocumentFailure::Unreadable, DocumentFailure::TooLarge, DocumentFailure::Protected}) {
      TEST_CHECK(decodeDocumentResult(encodeDocumentFailure(failure)).error() == failure);
    }
    // A failure the helper does not report reads as a document that could not be read.
    for (const auto failure :
         {DocumentFailure::Empty, DocumentFailure::PrivateKey, DocumentFailure::NotLocal, DocumentFailure::Cancelled}) {
      TEST_CHECK(decodeDocumentResult(encodeDocumentFailure(failure)).error() == DocumentFailure::Unreadable);
    }
    TEST_CHECK(encodeDocument(StyledDocument{}).size() == 4 + 1 + 4);
    TEST_CHECK(decodeDocumentResult(encodeDocument(StyledDocument{}))->blocks.empty());
  }

  // Big-endian fields of a hand-made answer.
  struct Answer {
    std::string bytes = "NDR1";
    Answer& u32(std::uint32_t value) {
      for (int shift = 24; shift >= 0; shift -= 8) {
        bytes += static_cast<char>((value >> static_cast<unsigned>(shift)) & 0xFFU);
      }
      return *this;
    }
    Answer& u8(std::uint8_t value) {
      bytes += static_cast<char>(value);
      return *this;
    }
    Answer& text(std::string_view value) {
      u32(static_cast<std::uint32_t>(value.size()));
      bytes += value;
      return *this;
    }
    // Flags 0 and one block: kind, heading, indent, columns, marker and line count, then `lines` as given.
    static Answer block(
        std::uint8_t kind, std::uint8_t heading, std::uint8_t indent, std::uint32_t columns, std::string_view marker,
        std::uint32_t lines
    ) {
      Answer answer;
      answer.u8(0).u32(1).u8(kind).u8(heading).u8(indent).u32(columns).text(marker).u32(lines);
      return answer;
    }
    // A line of one run: flag, run count, role, style and text.
    Answer& run(std::uint8_t flag, std::uint8_t role, std::uint8_t style, std::string_view value) {
      return u8(flag).u32(1).u8(role).u8(style).text(value);
    }
  };

  void refusesDamagedAnswers() {
    const auto damaged = [](const std::string& bytes) {
      const auto result = decodeDocumentResult(bytes);
      return !result.has_value() && result.error() == DocumentFailure::Unreadable;
    };
    constexpr auto kPlain = static_cast<std::uint8_t>(StyleRole::Plain);
    constexpr auto kHeading = static_cast<std::uint8_t>(StyleRole::Heading);
    TEST_CHECK(damaged(""));
    TEST_CHECK(damaged("NDR"));
    TEST_CHECK(damaged("XXXX"));
    TEST_CHECK(damaged("NDR1"));
    TEST_CHECK(damaged("NDE1"));
    TEST_CHECK(damaged("NDE1" + std::string(1, '\x09')));
    TEST_CHECK(damaged("NDE1" + std::string("\x01\x01", 2)));
    // The smallest valid answers decode; each damage below is one change to one of them.
    TEST_CHECK(decodeDocumentResult(Answer().u8(0).u32(0).bytes).has_value());
    TEST_CHECK(decodeDocumentResult(Answer::block(0, 0, 0, 0, "", 1).u8(0).u32(0).bytes).has_value());
    TEST_CHECK(decodeDocumentResult(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "x").bytes).has_value());
    TEST_CHECK(damaged(Answer().u8(16).u32(0).bytes));
    TEST_CHECK(damaged(Answer().u8(0).u32(2001).bytes));
    TEST_CHECK(damaged(Answer().u8(0).u32(0xFFFFFFFFU).bytes));
    TEST_CHECK(damaged(Answer().u8(0).u32(1).bytes));
    TEST_CHECK(damaged(Answer().u8(0).u32(0).bytes + "z"));
    // Block fields.
    TEST_CHECK(damaged(Answer::block(2, 0, 0, 0, "", 1).run(0, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 7, 0, 0, "", 1).run(0, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 9, 0, "", 1).run(0, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 1, "", 1).run(0, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 0).bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 2001).bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 0xFFFFFFFFU).bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, std::string(17, 'm'), 1).run(0, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "a\nb", 1).run(0, kPlain, 0, "x").bytes));
    // A table: whole rows of 1 to 32 columns, with no heading, indent or marker.
    TEST_CHECK(decodeDocumentResult(Answer::block(1, 0, 0, 2, "", 2).u8(0).u32(0).u8(0).u32(0).bytes).has_value());
    TEST_CHECK(damaged(Answer::block(1, 0, 0, 0, "", 2).u8(0).u32(0).u8(0).u32(0).bytes));
    TEST_CHECK(damaged(Answer::block(1, 0, 0, 33, "", 33).bytes));
    TEST_CHECK(damaged(Answer::block(1, 0, 0, 2, "", 3).u8(0).u32(0).u8(0).u32(0).u8(0).u32(0).bytes));
    TEST_CHECK(damaged(Answer::block(1, 1, 0, 1, "", 1).u8(0).u32(0).bytes));
    TEST_CHECK(damaged(Answer::block(1, 0, 1, 1, "", 1).u8(0).u32(0).bytes));
    TEST_CHECK(damaged(Answer::block(1, 0, 0, 1, "•", 1).u8(0).u32(0).bytes));
    // Lines and runs.
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(2, kPlain, 0, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, 3, 0, "x").bytes));
    TEST_CHECK(
        damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, static_cast<std::uint8_t>(StyleRole::Quote), 0, "x").bytes)
    );
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 4, "x").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "a\nb").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "a\rb").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, std::string("a\x01") + "b").bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "a\xFF").bytes));
    TEST_CHECK(decodeDocumentResult(Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, "a\tb").bytes).has_value());
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).u8(0).u32(0xFFFFFFFFU).bytes));
    TEST_CHECK(damaged(Answer::block(0, 0, 0, 0, "", 1).u8(0).u32(1).u8(kHeading).u8(0).u32(0xFFFFFFF0U).bytes + "x"));
    // The text and the lines stay within what the readers produce.
    TEST_CHECK(decodeDocumentResult(
                   Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, std::string(formats::kStyledTextBytes, 'x')).bytes
    )
                   .has_value());
    TEST_CHECK(damaged(
        Answer::block(0, 0, 0, 0, "", 1).run(0, kPlain, 0, std::string(formats::kStyledTextBytes + 1, 'x')).bytes
    ));
    Answer many;
    many.u8(0).u32(2);
    many.u8(0).u8(0).u8(0).u32(0).text("").u32(1).run(0, kPlain, 0, std::string(formats::kStyledTextBytes, 'x'));
    many.u8(0).u8(0).u8(0).u32(0).text("").u32(1).run(0, kPlain, 0, "y");
    TEST_CHECK(damaged(many.bytes));
    Answer lines;
    lines.u8(0).u32(2);
    lines.u8(0).u8(0).u8(0).u32(0).text("").u32(2000);
    for (int i = 0; i < 2000; ++i) {
      lines.u8(0).u32(0);
    }
    lines.u8(0).u8(0).u8(0).u32(0).text("").u32(1).u8(0).u32(0);
    TEST_CHECK(damaged(lines.bytes));

    // Every cut of a valid answer is damaged.
    const std::string whole = encodeDocument(sample());
    for (std::size_t size = 0; size < whole.size(); ++size) {
      TEST_CHECK(damaged(whole.substr(0, size)));
    }
    // Random bytes after a valid head give a defined answer: a document within the limits or the damaged error.
    std::mt19937 random(11);
    std::uniform_int_distribution<int> byte(0, 255);
    for (int round = 0; round < 2000; ++round) {
      std::string noise = round % 2 == 0 ? Answer::block(0, 0, 0, 0, "", 2).bytes : std::string("NDR1");
      for (int i = 0; i < 64; ++i) {
        noise += static_cast<char>(byte(random));
      }
      const auto result = decodeDocumentResult(noise);
      TEST_CHECK(result.has_value() || result.error() == DocumentFailure::Unreadable);
      if (result) {
        TEST_CHECK(result->blocks.size() <= formats::kStyledTextLines);
      }
    }
  }

  // Writes `members` as a ZIP archive, with each member named in `zeros` replaced by `mebibytes` MiB of deflated
  // zeros whose size the archive states only after the data.
  void writeWithZeros(
      const std::filesystem::path& path, std::vector<ZipMember> members, const std::vector<std::string>& zeros,
      int mebibytes
  ) {
    std::erase_if(members, [&](const ZipMember& member) { return std::ranges::contains(zeros, member.first); });
    archive* out = archive_write_new();
    TEST_CHECK(archive_write_set_format_zip(out) == ARCHIVE_OK);
    TEST_CHECK(archive_write_zip_set_compression_deflate(out) == ARCHIVE_OK);
    TEST_CHECK(archive_write_open_filename(out, path.c_str()) == ARCHIVE_OK);
    for (const auto& [name, bytes] : members) {
      archive_entry* entry = archive_entry_new();
      archive_entry_set_pathname(entry, name.c_str());
      archive_entry_set_filetype(entry, name.ends_with('/') ? AE_IFDIR : AE_IFREG);
      archive_entry_set_size(entry, static_cast<la_int64_t>(bytes.size()));
      TEST_CHECK(archive_write_header(out, entry) == ARCHIVE_OK);
      TEST_CHECK(archive_write_data(out, bytes.data(), bytes.size()) == static_cast<la_ssize_t>(bytes.size()));
      archive_entry_free(entry);
    }
    const std::string block(1024 * 1024, '\0');
    for (const auto& name : zeros) {
      archive_entry* entry = archive_entry_new();
      archive_entry_set_pathname(entry, name.c_str());
      archive_entry_set_filetype(entry, AE_IFREG);
      TEST_CHECK(archive_write_header(out, entry) == ARCHIVE_OK);
      for (int mib = 0; mib < mebibytes; ++mib) {
        TEST_CHECK(archive_write_data(out, block.data(), block.size()) == static_cast<la_ssize_t>(block.size()));
      }
      archive_entry_free(entry);
    }
    TEST_CHECK(archive_write_close(out) == ARCHIVE_OK);
    archive_write_free(out);
  }

  std::expected<StyledDocument, DocumentFailure>
  read(const std::filesystem::path& path, DocumentFormat format, const CancelToken& token = {}) {
    return readDocumentPreview(path, format, token);
  }

  void readsWordDocuments(const TemporaryFolder& folder) {
    const auto path = folder.path() / "report.docx";
    const std::string styles = R"(<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">)"
                               R"(<w:style w:styleId="Heading1"><w:name w:val="heading 1"/></w:style></w:styles>)";
    writeZip(
        path, docxMembers(paragraph("Report", R"(<w:pStyle w:val="Heading1"/>)") + paragraph("Body text"), styles)
    );
    const auto document = read(path, DocumentFormat::Word);
    if (!document) {
      std::println("{}", documentFailureMessage(document.error()));
    }
    TEST_CHECK(document.has_value());
    TEST_CHECK(document->blocks.size() == 2 && !document->truncated());
    TEST_CHECK(document->blocks[0].heading == 1 && text(*document, 0) == "Report");
    TEST_CHECK(text(*document, 1) == "Body text");

    // A table and a list survive the helper's answer.
    const auto rich = folder.path() / "rich.docx";
    writeZip(
        rich,
        docxMembers(
            "<w:tbl><w:tr><w:tc>" + paragraph("A1") + "</w:tc><w:tc>" + paragraph("B1") + "</w:tc></w:tr></w:tbl>"
        )
    );
    const auto table = read(rich, DocumentFormat::Word);
    TEST_CHECK(table.has_value() && table->blocks.at(0).kind == BlockKind::Table && table->blocks[0].columns == 2);
    TEST_CHECK(text(*table, 0, 0) == "A1" && text(*table, 0, 1) == "B1");

    // Word's names do not read as OpenDocument, and the other way round.
    TEST_CHECK(read(path, DocumentFormat::OpenDocument).error() == DocumentFailure::Unreadable);
  }

  void readsOpenDocuments(const TemporaryFolder& folder) {
    const auto path = folder.path() / "notes.odt";
    writeZip(
        path,
        odtMembers(R"(<text:h text:outline-level="2">Notes</text:h><text:p>First <text:span>line</text:span></text:p>)")
    );
    const auto document = read(path, DocumentFormat::OpenDocument);
    TEST_CHECK(document.has_value() && document->blocks.size() == 2);
    TEST_CHECK(document->blocks[0].heading == 2 && text(*document, 0) == "Notes");
    TEST_CHECK(text(*document, 1) == "First line");
    TEST_CHECK(read(path, DocumentFormat::Word).error() == DocumentFailure::Unreadable);
  }

  void skipsUnusedMembers(const TemporaryFolder& folder) {
    const auto path = folder.path() / "heavy.docx";
    writeWithZeros(path, docxMembers(paragraph("Light")), {"word/media/big.bin", "word/embeddings/oleObject1.bin"}, 65);
    const auto document = read(path, DocumentFormat::Word);
    TEST_CHECK(document.has_value() && text(*document, 0) == "Light");
  }

  void cutsLongDocuments(const TemporaryFolder& folder) {
    std::string body;
    for (int i = 0; i < 5000; ++i) {
      body += paragraph("a line of text");
    }
    const auto path = folder.path() / "long.docx";
    writeZip(path, docxMembers(body));
    const auto document = read(path, DocumentFormat::Word);
    TEST_CHECK(document.has_value() && document->linesCapped && document->truncated());
    TEST_CHECK(document->blocks.size() == formats::kStyledTextLines);
  }

  std::size_t textBytes(const StyledDocument& document) {
    std::size_t bytes = 0;
    for (const auto& block : document.blocks) {
      for (const auto& line : block.lines) {
        bytes += formats::joinedText(line).size();
      }
    }
    return bytes;
  }

  // 200 cells of 1,000 one-letter paragraphs each: 200 KiB of letters and as many separators, each cell just under
  // the column limit. The separators are text like any other, so what the reader builds stays within the limit.
  constexpr int kCells = 200;
  constexpr int kLettersPerCell = 1000;

  void cellHeavyDocumentsAtTheLimitDecode() {
    StyledDocument document;
    formats::DocumentTextBuilder builder(document, {});
    builder.beginTable();
    for (int cell = 0; cell < kCells; ++cell) {
      builder.beginCell();
      for (int i = 0; i < kLettersPerCell; ++i) {
        builder.beginParagraph({});
        builder.addText("a", {});
        builder.endParagraph();
      }
      builder.endCell();
      if (cell % 10 == 9) {
        builder.endRow();
      }
    }
    builder.endTable();
    TEST_CHECK(document.bytesCapped);
    TEST_CHECK(textBytes(document) <= formats::kStyledTextBytes);
    TEST_CHECK(textBytes(document) + 4 > formats::kStyledTextBytes);
    const auto decoded = decodeDocumentResult(encodeDocument(document));
    TEST_CHECK(decoded.has_value() && decoded->bytesCapped);
    TEST_CHECK(textBytes(*decoded) == textBytes(document));
  }

  void cellHeavyFilesAreReadByTheHelper(const TemporaryFolder& folder) {
    std::string cell;
    for (int i = 0; i < kLettersPerCell; ++i) {
      cell += "<w:p><w:r><w:t>a</w:t></w:r></w:p>";
    }
    std::string rows;
    for (int row = 0; row < kCells / 10; ++row) {
      rows += "<w:tr>";
      for (int column = 0; column < 10; ++column) {
        rows += "<w:tc>" + cell + "</w:tc>";
      }
      rows += "</w:tr>";
    }
    const auto path = folder.path() / "cells.docx";
    writeZip(path, docxMembers("<w:tbl>" + rows + "</w:tbl>"));
    const auto document = read(path, DocumentFormat::Word);
    TEST_CHECK(document.has_value() && document->bytesCapped);
    TEST_CHECK(document->blocks.at(0).kind == BlockKind::Table);
    TEST_CHECK(textBytes(*document) <= formats::kStyledTextBytes);
    TEST_CHECK(textBytes(*document) + 4 > formats::kStyledTextBytes);
  }

  void refusesHostileFiles(const TemporaryFolder& folder) {
    const auto text = folder.path() / "fake.docx";
    writeFile(text, "this is not a zip archive\n");
    TEST_CHECK(read(text, DocumentFormat::Word).error() == DocumentFailure::Unreadable);
    TEST_CHECK(read(folder.path() / "missing.docx", DocumentFormat::Word).error() == DocumentFailure::Unreadable);
    TEST_CHECK(read(folder.path(), DocumentFormat::Word).error() == DocumentFailure::Unreadable);

    const auto empty = folder.path() / "empty.docx";
    writeFile(empty, "");
    TEST_CHECK(read(empty, DocumentFormat::Word).error() == DocumentFailure::Empty);

    // A sparse file past the size limit is refused before any helper starts.
    const auto huge = folder.path() / "huge.docx";
    writeFile(huge, "");
    std::filesystem::resize_file(huge, kMaxDocumentFileBytes + 1);
    TEST_CHECK(read(huge, DocumentFormat::Word).error() == DocumentFailure::TooLarge);

    // A package without its text, with text that is not XML, and one that is the wrong kind of XML.
    const auto missing = folder.path() / "nodocument.docx";
    writeZip(missing, {{"[Content_Types].xml", "<Types/>"}});
    TEST_CHECK(read(missing, DocumentFormat::Word).error() == DocumentFailure::Unreadable);
    const auto broken = folder.path() / "broken.docx";
    writeZip(broken, {{"word/document.xml", "<w:document><w:body><w:p>"}});
    TEST_CHECK(read(broken, DocumentFormat::Word).error() == DocumentFailure::Unreadable);

    // A password-protected document is an OLE compound file whose directory names an EncryptedPackage stream, in
    // UTF-16LE, wherever in the file it lies.
    const std::string ole("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
    const std::string name("E\0n\0c\0r\0y\0p\0t\0e\0d\0P\0a\0c\0k\0a\0g\0e\0", 32);
    const auto protectedFile = folder.path() / "secret.docx";
    writeFile(protectedFile, ole + std::string(512, '\0') + name + std::string(100, '\0'));
    TEST_CHECK(read(protectedFile, DocumentFormat::Word).error() == DocumentFailure::Protected);
    TEST_CHECK(read(protectedFile, DocumentFormat::OpenDocument).error() == DocumentFailure::Unreadable);
    // The name across the boundary of two reads, and far into a large file.
    constexpr std::size_t kRead = 1024 * 1024;
    const auto split = folder.path() / "split.docx";
    writeFile(split, ole + std::string(kRead - 8 - 10, 'x') + name + std::string(64, 'x'));
    TEST_CHECK(read(split, DocumentFormat::Word).error() == DocumentFailure::Protected);
    const auto deep = folder.path() / "deep.docx";
    writeFile(deep, ole + std::string(30 * kRead, 'x') + name);
    TEST_CHECK(read(deep, DocumentFormat::Word).error() == DocumentFailure::Protected);
    // Any other compound file, such as an old .doc under a new name, only could not be read.
    const auto legacy = folder.path() / "legacy.docx";
    writeFile(legacy, ole + std::string(4096, '\0') + "W\0o\0r\0d\0D\0o\0c\0u\0m\0e\0n\0t\0");
    TEST_CHECK(read(legacy, DocumentFormat::Word).error() == DocumentFailure::Unreadable);
    const auto longLegacy = folder.path() / "long-legacy.docx";
    writeFile(longLegacy, ole + std::string(3 * kRead + 5, 'x'));
    TEST_CHECK(read(longLegacy, DocumentFormat::Word).error() == DocumentFailure::Unreadable);
    // A name cut short is not the name.
    const auto cut = folder.path() / "cut.docx";
    writeFile(cut, ole + std::string(64, '\0') + name.substr(0, 30));
    TEST_CHECK(read(cut, DocumentFormat::Word).error() == DocumentFailure::Unreadable);

    // A text part of deflated zeros that unpacks past the member limit.
    const auto bomb = folder.path() / "bomb.docx";
    writeWithZeros(bomb, docxMembers(""), {"word/document.xml"}, 33);
    TEST_CHECK(std::filesystem::file_size(bomb) < 1024 * 1024);
    TEST_CHECK(read(bomb, DocumentFormat::Word).error() == DocumentFailure::TooLarge);
    const auto odfBomb = folder.path() / "bomb.odt";
    writeWithZeros(odfBomb, odtMembers(""), {"content.xml"}, 33);
    TEST_CHECK(read(odfBomb, DocumentFormat::OpenDocument).error() == DocumentFailure::TooLarge);

    // Parts that are each within their limit but together past the total.
    const auto together = folder.path() / "together.docx";
    writeWithZeros(together, docxMembers(""), {"word/document.xml", "word/styles.xml", "word/numbering.xml"}, 30);
    TEST_CHECK(read(together, DocumentFormat::Word).error() == DocumentFailure::TooLarge);

    CancelToken cancelled;
    cancelled.cancel();
    TEST_CHECK(read(missing, DocumentFormat::Word, cancelled).error() == DocumentFailure::Cancelled);
  }

  void rejectsBadWorkerArguments() {
    const std::vector<std::string_view> none;
    TEST_CHECK(runDocumentPreviewWorker(none) == 2);
    const std::vector<std::string_view> unknown{"pdf"};
    TEST_CHECK(runDocumentPreviewWorker(unknown) == 2);
    const std::vector<std::string_view> extra{"word", "0"};
    TEST_CHECK(runDocumentPreviewWorker(extra) == 2);
    TEST_CHECK((documentPreviewArguments(DocumentFormat::Word).back() == "word"));
    TEST_CHECK((documentPreviewArguments(DocumentFormat::OpenDocument).back() == "odf"));
  }

  // Starts a load and runs the main context until it answers; fails when it answers twice.
  DocumentResult load(const std::filesystem::path& path, const CancelToken& token = {}) {
    std::optional<DocumentResult> result;
    int answers = 0;
    startDocumentLoad(
        {.location = Location::fromPath(path.string()), .name = path.filename().string(), .contentType = {}}, token,
        [&](DocumentResult value) {
          ++answers;
          result = std::move(value);
        }
    );
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!result) {
      while (g_main_context_iteration(nullptr, FALSE) != FALSE) {
      }
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // A late second answer would arrive in these iterations.
    for (int i = 0; i < 20; ++i) {
      g_main_context_iteration(nullptr, FALSE);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(answers == 1);
    return std::move(*result);
  }

  void loadsDocuments(const TemporaryFolder& folder) {
    const auto path = folder.path() / "loaded.docx";
    writeZip(path, docxMembers(paragraph("Hello")));
    const auto loaded = load(path);
    TEST_CHECK(loaded.has_value() && text(**loaded, 0) == "Hello");
    TEST_CHECK(documentTextBytes(**loaded) == 5);

    const auto odt = folder.path() / "loaded.odt";
    writeZip(odt, odtMembers("<text:p>Hello again</text:p>"));
    TEST_CHECK(load(odt).has_value());

    TEST_CHECK(load(folder.path() / "absent.docx").error() == DocumentFailure::Unreadable);
    const auto other = folder.path() / "other.txt";
    writeFile(other, "text");
    TEST_CHECK(load(other).error() == DocumentFailure::Unreadable);
    TEST_CHECK(load(folder.path() / "empty.docx").error() == DocumentFailure::Empty);

    CancelToken cancelled;
    cancelled.cancel();
    TEST_CHECK(load(path, cancelled).error() == DocumentFailure::Cancelled);

    // Text that holds private key material is not shown.
    const auto key = folder.path() / "key.docx";
    writeZip(
        key,
        docxMembers(
            paragraph("-----BEGIN OPENSSH PRIVATE KEY-----")
            + paragraph("b3BlbnNzaC1rZXktdjEAAAAABG5vbmU")
            + paragraph("-----END OPENSSH PRIVATE KEY-----")
        )
    );
    TEST_CHECK(load(key).error() == DocumentFailure::PrivateKey);
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--document-preview-worker") {
    return luciole::runDocumentPreviewWorker(std::span(args).subspan(1));
  }
  classifiesFiles();
  failureSentences();
  roundTrips();
  refusesDamagedAnswers();
  rejectsBadWorkerArguments();
  cellHeavyDocumentsAtTheLimitDecode();
  const TemporaryFolder folder;
  readsWordDocuments(folder);
  readsOpenDocuments(folder);
  skipsUnusedMembers(folder);
  cutsLongDocuments(folder);
  cellHeavyFilesAreReadByTheHelper(folder);
  refusesHostileFiles(folder);
  loadsDocuments(folder);
  std::println("document-preview: all checks passed");
  return 0;
}
