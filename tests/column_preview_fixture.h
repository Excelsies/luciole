#pragma once

#include "animation_files.h"
#include "pdf_fixture.h"
#include "system_data_dirs.h"
#include "table_fixture.h"
#include "temp_folder.h"
#include "test_check.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <glib.h>
#include <string>
#include <string_view>
#include <vector>

// One real file of each column preview kind in a private folder under the system's temporary directory, which goes
// with everything in it when the fixture goes. HOME and the XDG config, data and cache folders point inside it, so
// nothing under the user's home is read or written; the system's MIME database still types the files.
namespace luciole::test::preview {
  namespace fs = std::filesystem;
  using table::writeFile;

  // The path the programs are looked up in, for as long as it lives; "/nonexistent" is a system with none of them.
  class PathScope {
  public:
    explicit PathScope(const std::string& path) : m_before(g_getenv("PATH") ? g_getenv("PATH") : "") {
      TEST_CHECK(g_setenv("PATH", path.c_str(), TRUE) != FALSE);
    }
    ~PathScope() { g_setenv("PATH", m_before.c_str(), TRUE); }
    PathScope(const PathScope&) = delete;
    PathScope& operator=(const PathScope&) = delete;

  private:
    std::string m_before;
  };

  inline std::string_view cssText() {
    return ":root {\n"
           "  --accent: #3584e4;\n"
           "  --warning: rgb(230, 97, 0);\n"
           "  --success: hsl(150 70% 40%);\n"
           "}\n\n"
           "/* buttons */\n"
           "button.primary {\n"
           "  color: #ffffff;\n"
           "  background: #9141ac;\n"
           "  border: 1px solid #e01b24;\n"
           "  padding: 4px 12px;\n"
           "}\n";
  }

  inline std::string_view markdownText() {
    return "# Release notes\n\n"
           "Columns ahead now preview **tables**, *models* and `archives`.\n\n"
           "## Changes\n\n"
           "- Faster folder measures\n"
           "- A new flow ribbon\n\n"
           "> Quoted words stay quiet.\n\n"
           "```sh\nmeson compile -C build\n```\n";
  }

  inline std::string csvText(std::size_t rows) {
    std::string text = "name,size,modified\n";
    for (std::size_t row = 0; row < rows; ++row) {
      text += std::format("file-{:03}.txt,{},2026-11-{:02}\n", row, (row + 1) * 1024, 1 + (row % 28));
    }
    return text;
  }

  // A table of `columns` columns with long names, `rows` rows of numbers under them.
  inline std::string wideCsv(std::size_t rows, std::size_t columns) {
    std::string text = "id";
    for (std::size_t column = 0; column < columns; ++column) {
      text += std::format(",column-{:02}-with-a-long-name", column);
    }
    text += '\n';
    for (std::size_t row = 0; row < rows; ++row) {
      text += std::to_string(row);
      for (std::size_t column = 0; column < columns; ++column) {
        text += std::format(",{}", (row * 31) + column);
      }
      text += '\n';
    }
    return text;
  }

  // An ASCII STL of a tetrahedron, Z up.
  inline std::string_view stlText() {
    return "solid tetra\n"
           "facet normal 0 0 -1\n outer loop\n  vertex 0 0 0\n  vertex 1 0 0\n  vertex 0 1 0\n endloop\nendfacet\n"
           "facet normal 0 -1 0\n outer loop\n  vertex 0 0 0\n  vertex 0 0 1\n  vertex 1 0 0\n endloop\nendfacet\n"
           "facet normal -1 0 0\n outer loop\n  vertex 0 0 0\n  vertex 0 1 0\n  vertex 0 0 1\n endloop\nendfacet\n"
           "facet normal 1 1 1\n outer loop\n  vertex 1 0 0\n  vertex 0 0 1\n  vertex 0 1 0\n endloop\nendfacet\n"
           "endsolid tetra\n";
  }

  // Bytes that are neither text nor any known format.
  inline std::string binaryBytes() {
    std::string bytes;
    for (int i = 0; i < 300; ++i) {
      bytes.push_back(static_cast<char>((i * 37 + 11) % 256));
      bytes.push_back('\0');
    }
    return bytes;
  }

  // A mono 8 kHz PCM WAV of `samples` zero samples.
  inline std::string wavBytes(std::uint32_t samples) {
    const auto u32 = [](std::uint32_t value) {
      return std::string{
          static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU),
          static_cast<char>((value >> 16U) & 0xFFU), static_cast<char>((value >> 24U) & 0xFFU)
      };
    };
    const auto u16 = [](std::uint16_t value) {
      return std::string{static_cast<char>(value & 0xFFU), static_cast<char>((value >> 8U) & 0xFFU)};
    };
    const std::uint32_t data = samples * 2;
    return "RIFF"
        + u32(36 + data)
        + "WAVEfmt "
        + u32(16)
        + u16(1)
        + u16(1)
        + u32(8000)
        + u32(16000)
        + u16(2)
        + u16(16)
        + "data"
        + u32(data)
        + std::string(data, '\0');
  }

  // A Word document: a title, a paragraph with bold and italic runs, a bulleted list and a table.
  inline std::vector<table::ZipMember> letterMembers() {
    constexpr std::string_view kW = R"(xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main")";
    const auto run = [](std::string_view text, std::string_view properties = {}) {
      return std::format("<w:r>{}<w:t xml:space=\"preserve\">{}</w:t></w:r>", properties, text);
    };
    const auto item = [&](std::string_view text) {
      return std::format(
          R"(<w:p><w:pPr><w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr></w:pPr>{}</w:p>)", run(text)
      );
    };
    const auto cell = [&](std::string_view text) { return std::format("<w:tc><w:p>{}</w:p></w:tc>", run(text)); };
    const std::string body = std::format(
        R"(<w:p><w:pPr><w:pStyle w:val="Heading1"/></w:pPr>{}</w:p>)"
        "<w:p>{}{}{}</w:p>{}{}"
        "<w:tbl><w:tr>{}{}</w:tr><w:tr>{}{}</w:tr></w:tbl>",
        run("Quarterly letter"), run("The budget is "), run("on track", "<w:rPr><w:b/></w:rPr>"),
        run(" and the roadmap is steady.", "<w:rPr><w:i/></w:rPr>"), item("Hire two engineers"),
        item("Ship the preview"), cell("Item"), cell("Cost"), cell("Rent"), cell("120.5")
    );
    return {
        {"[Content_Types].xml", "<Types/>"},
        {"word/document.xml", std::format("<w:document {}><w:body>{}</w:body></w:document>", kW, body)},
        {"word/styles.xml",
         std::format(
             R"(<w:styles {}><w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/></w:style>)"
             "</w:styles>",
             kW
         )},
        {"word/numbering.xml",
         std::format(
             R"(<w:numbering {}><w:abstractNum w:abstractNumId="0"><w:lvl w:ilvl="0"><w:numFmt w:val="bullet"/>)"
             R"(</w:lvl></w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num></w:numbering>)",
             kW
         )},
    };
  }

  // A Word document of `paragraphs` one-line paragraphs.
  inline std::vector<table::ZipMember> longLetterMembers(std::size_t paragraphs) {
    std::string body;
    for (std::size_t i = 0; i < paragraphs; ++i) {
      body += std::format("<w:p><w:r><w:t>Paragraph {}</w:t></w:r></w:p>", i);
    }
    return {
        {"word/document.xml",
         std::format(
             R"(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>{}</w:body></w:document>)",
             body
         )},
    };
  }

  // An OpenDocument text with a heading, a paragraph with a bold span and a numbered list.
  inline std::vector<table::ZipMember> notesMembers() {
    return {
        {"mimetype", "application/vnd.oasis.opendocument.text"},
        {"content.xml",
         R"(<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" )"
         R"(xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" )"
         R"(xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" )"
         R"(xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0">)"
         R"(<office:automatic-styles><style:style style:name="T1" style:family="text">)"
         R"(<style:text-properties fo:font-weight="bold"/></style:style>)"
         R"(<text:list-style style:name="L1"><text:list-level-style-number text:level="1"/></text:list-style>)"
         R"(</office:automatic-styles><office:body><office:text>)"
         R"(<text:h text:outline-level="1">Meeting notes</text:h>)"
         R"(<text:p>We agreed on the <text:span text:style-name="T1">new plan</text:span>.</text:p>)"
         R"(<text:list text:style-name="L1"><text:list-item><text:p>Write it down</text:p></text:list-item>)"
         R"(<text:list-item><text:p>Send it round</text:p></text:list-item></text:list>)"
         R"(</office:text></office:body></office:document-content>)"},
    };
  }

  class PreviewFiles {
  public:
    PreviewFiles() {
      fs::create_directories(m_base / "home");
      for (const char* variable : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"}) {
        g_setenv(variable, (m_base / "home").c_str(), TRUE);
      }
      luciole::test::noSystemData();
      // XDG_RUNTIME_DIR stays: the image decoders need the real one.
      m_folder = m_base / "files";
      fs::create_directories(m_folder / "folder");
      writeFile(m_folder / "style.css", cssText());
      writeFile(m_folder / "notes.md", markdownText());
      writeFile(m_folder / "data.csv", csvText(40));
      writeFile(m_folder / "data.tsv", "a\tb\n1\t2\n3\t4\n");
      writeFile(m_folder / "tiny.csv", "name,size\nalpha.txt,12\nbeta.txt,340\ngamma.txt,5600\ndelta.txt,78000\n");
      writeFile(m_folder / "wide-short.csv", wideCsv(4, 30));
      writeFile(m_folder / "wide-long.csv", wideCsv(300, 30));
      writeFile(
          m_folder / "data.json",
          R"({"name": "luciole", "sizes": [1, 2, 3], "ok": true})"
          "\n"
      );
      writeFile(m_folder / "config.yaml", "name: luciole\nitems:\n  - one\n  - two\n");
      writeFile(m_folder / "setup.ini", "[main]\nkey = value\n");
      writeFile(m_folder / "feed.xml", "<?xml version=\"1.0\"?>\n<feed><title>News</title></feed>\n");
      writeFile(m_folder / "fix.diff", "--- a/x\n+++ b/x\n@@ -1 +1 @@\n-old\n+new\n");
      writeFile(m_folder / "cube.stl", stlText());
      writeFile(m_folder / "blob.bin", binaryBytes());
      writeFile(
          m_folder / "id_test",
          "-----BEGIN OPENSSH PRIVATE KEY-----\nb3BlbnNzaC1rZXktdjEAAAAABG5vbmU=\n-----END OPENSSH PRIVATE KEY-----\n"
      );
      writeFile(m_folder / "paper.pdf", pdf::plain(3));
      writeFile(m_folder / "face.ttf", "not a font, only a name\n");
      writeFile(m_folder / "tone.wav", wavBytes(1600));
      table::writeZip(
          m_folder / "book.xlsx",
          table::xlsxMembers(
              {{"Budget", sheetRows()}, {"Notes", std::format("<row r=\"1\">{}</row>", table::textCell("A1", "x"))}}
          )
      );
      table::writeZip(
          m_folder / "book.ods",
          table::odsMembers(
              {{"Sheet1",
                "<table:table-row><table:table-cell office:value-type=\"string\">"
                "<text:p>ods</text:p></table:table-cell></table:table-row>"}}
          )
      );
      table::writeZip(m_folder / "letter.docx", letterMembers());
      table::writeZip(m_folder / "notes.odt", notesMembers());
      table::writeZip(m_folder / "long.docx", longLetterMembers(3000));
      table::writeZip(m_folder / "blank.docx", longLetterMembers(0));
      writeFile(m_folder / "broken.docx", "this is not a Word document\n");
      writeFile(
          m_folder / "locked.docx",
          std::string("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)
              + std::string(512, '\0')
              + std::string("E\0n\0c\0r\0y\0p\0t\0e\0d\0P\0a\0c\0k\0a\0g\0e\0", 32)
      );
      writeFile(m_folder / "empty.docx", "");
      table::writeZip(
          m_folder / "secret.docx",
          {{"word/document.xml",
            R"(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>)"
            "<w:p><w:r><w:t>-----BEGIN OPENSSH PRIVATE KEY-----</w:t></w:r></w:p>"
            "<w:p><w:r><w:t>b3BlbnNzaC1rZXktdjEAAAAABG5vbmU=</w:t></w:r></w:p>"
            "<w:p><w:r><w:t>-----END OPENSSH PRIVATE KEY-----</w:t></w:r></w:p></w:body></w:document>"}}
      );
      table::writeZip(
          m_folder / "pack.zip",
          {{"docs/", ""},
           {"docs/readme.txt", "hello archive\n"},
           {"src/", ""},
           {"src/main.cpp", std::string(5000, 'c')},
           {"data.bin", std::string(70000, 'd')}}
      );
      std::vector<table::ZipMember> many;
      many.reserve(150);
      for (int entry = 0; entry < 150; ++entry) {
        many.emplace_back(
            std::format("src/module-{:03}/file-{:03}.cpp", entry / 10, entry), std::string(100 + entry, 'x')
        );
      }
      table::writeZip(m_folder / "large.zip", many);
      const std::vector<::test::FlatFrame> frames{
          {.rgba = {224, 27, 36, 255}, .delayMs = 80},
          {.rgba = {53, 132, 228, 255}, .delayMs = 80},
          {.rgba = {46, 194, 126, 255}, .delayMs = 80},
      };
      TEST_CHECK(::test::writeBytes(m_folder / "spin.gif", ::test::animatedGif(96, 64, frames, 0)));
      TEST_CHECK(::test::writeBytes(m_folder / "still.png", ::test::stillPng(96, 64, {120, 80, 200, 255})));
    }
    PreviewFiles(const PreviewFiles&) = delete;
    PreviewFiles& operator=(const PreviewFiles&) = delete;
    PreviewFiles(PreviewFiles&&) = delete;
    PreviewFiles& operator=(PreviewFiles&&) = delete;

    const fs::path& folder() const noexcept { return m_folder; }
    // The private user data folder, where a test installs its own thumbnailers.
    fs::path home() const { return m_base / "home"; }

  private:
    static std::string sheetRows() {
      std::string rows = std::format(
          "<row r=\"1\">{}{}{}</row>", table::textCell("A1", "Item"), table::textCell("B1", "Cost"),
          table::textCell("C1", "Share")
      );
      constexpr std::array kItems{"Rent", "Food", "Travel", "Books", "Tools", "Music"};
      for (std::size_t i = 0; i < kItems.size(); ++i) {
        const auto row = i + 2;
        rows += std::format(
            "<row r=\"{}\">{}{}{}</row>", row, table::textCell(std::format("A{}", row), kItems[i]),
            table::numberCell(std::format("B{}", row), 120.5 * static_cast<double>(i + 1)),
            table::numberCell(std::format("C{}", row), 0.05 * static_cast<double>(i + 1))
        );
      }
      return rows;
    }

    TempFolder m_tempFolder{"luciole-column-preview"};
    fs::path m_base = m_tempFolder.path();
    fs::path m_folder;
  };
} // namespace luciole::test::preview
