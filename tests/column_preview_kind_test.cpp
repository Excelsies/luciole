#include "formats/styled_text.h"
#include "fs/archive_type.h"
#include "fs/file_error.h"
#include "fs/location.h"
#include "i18n/i18n.h"
#include "imaging/text_document_loader.h"
#include "operations/archive_service.h"
#include "test_check.h"
#include "ui/workbench/column_preview_content.h"

#include <array>
#include <cstdint>
#include <glib.h>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  constexpr std::string_view kSevenZipNeeded =
      "Encrypted 7z and RAR archives need the 7-Zip command (7zz or 7z) installed.";
  constexpr std::string_view kMultipartRar = "Multipart RAR archives are not supported yet.";
  using luciole::ColumnPreviewFacts;
  using luciole::ColumnPreviewKind;
  using luciole::Location;
  using Kind = ColumnPreviewKind;

  std::string factsText(const ColumnPreviewFacts& facts, luciole::TimeFormat timeFormat = luciole::TimeFormat::Hour24) {
    return luciole::columnPreviewFactsText(facts, timeFormat);
  }

  struct Row {
    std::string_view name;
    std::string_view type;
    Kind withPlayback;
    Kind withoutPlayback;
  };

  // One or more rows per family of the preview table in the Workbench design.
  constexpr std::array kRows{
      // Raster and vector images: the picture, drawn in the slot.
      Row{"photo.jpg", "image/jpeg", Kind::Picture, Kind::Picture},
      Row{"logo.svg", "image/svg+xml", Kind::Picture, Kind::Picture},
      Row{"scan.tiff", "image/tiff", Kind::Picture, Kind::Picture},
      Row{"raw.heic", "image/heif", Kind::Picture, Kind::Picture},
      // Animated images: every type that can move is played, and turns out still by its frames.
      Row{"spin.gif", "image/gif", Kind::Animation, Kind::Animation},
      Row{"spin.png", "image/png", Kind::Animation, Kind::Animation},
      Row{"spin.apng", "image/apng", Kind::Animation, Kind::Animation},
      Row{"spin.webp", "image/webp", Kind::Animation, Kind::Animation},
      Row{"spin.avif", "image/avif", Kind::Animation, Kind::Animation},
      // Video and audio: playback when the build has it, else the still.
      Row{"clip.mp4", "video/mp4", Kind::Media, Kind::Still},
      Row{"clip.webm", "video/webm", Kind::Media, Kind::Still},
      Row{"tone.ogg", "audio/ogg", Kind::Media, Kind::Still},
      Row{"song.flac", "audio/flac", Kind::Media, Kind::Still},
      Row{"untyped.mkv", "", Kind::Media, Kind::Still},
      // Text, code, JSON, YAML, TOML, INI, XML and diffs.
      Row{"notes.txt", "text/plain", Kind::Text, Kind::Text},
      Row{"main.cpp", "text/x-c++src", Kind::Text, Kind::Text},
      Row{"style.css", "text/css", Kind::Text, Kind::Text},
      Row{"page.html", "text/html", Kind::Text, Kind::Text},
      Row{"data.json", "application/json", Kind::Text, Kind::Text},
      Row{"site.webmanifest", "application/manifest+json", Kind::Text, Kind::Text},
      Row{"config.yaml", "application/yaml", Kind::Text, Kind::Text},
      Row{"compose.yml", "application/x-yaml", Kind::Text, Kind::Text},
      Row{"Cargo.toml", "application/toml", Kind::Text, Kind::Text},
      Row{"setup.ini", "text/plain", Kind::Text, Kind::Text},
      Row{"feed.xml", "application/xml", Kind::Text, Kind::Text},
      Row{"news.rss", "application/rss+xml", Kind::Text, Kind::Text},
      Row{"fix.diff", "text/x-patch", Kind::Text, Kind::Text},
      Row{"run.sh", "application/x-shellscript", Kind::Text, Kind::Text},
      Row{"app.desktop", "application/x-desktop", Kind::Text, Kind::Text},
      Row{"query.sql", "application/sql", Kind::Text, Kind::Text},
      Row{"Makefile", "text/x-makefile", Kind::Text, Kind::Text},
      Row{"flake.nix", "application/octet-stream", Kind::Text, Kind::Text}, // the name knows it
      // Markdown: rendered blocks in the same view.
      Row{"README.md", "text/markdown", Kind::Text, Kind::Text},
      Row{"guide.markdown", "", Kind::Text, Kind::Text},
      // CSV and TSV, by type or by name.
      Row{"data.csv", "text/csv", Kind::Table, Kind::Table},
      Row{"export.csv", "text/plain", Kind::Table, Kind::Table},
      Row{"data.tsv", "text/tab-separated-values", Kind::Table, Kind::Table},
      // XLSX and ODS.
      Row{"book.xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", Kind::Table, Kind::Table},
      Row{"book.ods", "application/vnd.oasis.opendocument.spreadsheet", Kind::Table, Kind::Table},
      // PDF: every page. Presentations: the page's own preview.
      Row{"paper.pdf", "application/pdf", Kind::Pdf, Kind::Pdf},
      Row{"slides.odp", "application/vnd.oasis.opendocument.presentation", Kind::Still, Kind::Still},
      Row{"slides.pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation", Kind::Still,
          Kind::Still},
      Row{"letter.rtf", "application/rtf", Kind::Still, Kind::Still},
      // Word and OpenDocument text: the text of the document, by type or by name.
      Row{"letter.docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document", Kind::Document,
          Kind::Document},
      Row{"letter.docm", "application/vnd.ms-word.document.macroEnabled.12", Kind::Document, Kind::Document},
      Row{"form.dotx", "application/vnd.openxmlformats-officedocument.wordprocessingml.template", Kind::Document,
          Kind::Document},
      Row{"form.dotm", "application/vnd.ms-word.template.macroEnabled.12", Kind::Document, Kind::Document},
      Row{"notes.odt", "application/vnd.oasis.opendocument.text", Kind::Document, Kind::Document},
      Row{"form.ott", "application/vnd.oasis.opendocument.text-template", Kind::Document, Kind::Document},
      Row{"untyped.docx", "", Kind::Document, Kind::Document},
      Row{"zipped.docx", "application/zip", Kind::Document, Kind::Document},
      Row{"Report.DOCX", "application/octet-stream", Kind::Document, Kind::Document},
      // Fonts: the font sheet.
      Row{"Inter.ttf", "font/ttf", Kind::Still, Kind::Still},
      Row{"Inter.woff2", "font/woff2", Kind::Still, Kind::Still},
      // Archives: a listing of the entries.
      Row{"pack.zip", "application/zip", Kind::Archive, Kind::Archive},
      Row{"pack.tar", "application/x-tar", Kind::Archive, Kind::Archive},
      Row{"pack.7z", "application/x-7z-compressed", Kind::Archive, Kind::Archive},
      Row{"untyped.zip", "", Kind::Archive, Kind::Archive},
      // 3D models: the orbit view, by name.
      Row{"cube.stl", "model/stl", Kind::Mesh, Kind::Mesh},
      Row{"cube.obj", "model/obj", Kind::Mesh, Kind::Mesh},
      Row{"cube.ply", "application/octet-stream", Kind::Mesh, Kind::Mesh},
      Row{"scene.gltf", "model/gltf+json", Kind::Mesh, Kind::Mesh},
      Row{"scene.glb", "model/gltf-binary", Kind::Mesh, Kind::Mesh},
      // Everything else: facts and hex for a file of unknown type, the page's own preview for the rest.
      Row{"blob.bin", "application/octet-stream", Kind::Binary, Kind::Binary},
      Row{"noname", "", Kind::Binary, Kind::Binary},
      Row{"empty", "application/x-zerosize", Kind::Binary, Kind::Binary},
      Row{"a.out", "application/x-executable", Kind::Still, Kind::Still},
      Row{"part.3mf", "model/3mf", Kind::Notice, Kind::Notice}, // a 3D format known by name only
      Row{"disk.iso", "application/vnd.efi.iso", Kind::Still, Kind::Still},
      // Key files are read as text so their loader can refuse them; the bytes decide, never the name.
      Row{"server.pem", "application/x-pem-file", Kind::Text, Kind::Text},
      Row{"signing.asc", "application/pgp-keys", Kind::Text, Kind::Text},
      // Certificate and key containers a MIME database may type in many ways: all are read, and the bytes decide.
      Row{"bundle.pem", "application/pkcs7-mime", Kind::Text, Kind::Text},
      Row{"chain.crt", "application/pkix-cert", Kind::Text, Kind::Text},
      Row{"store.p12", "application/x-pkcs12", Kind::Text, Kind::Text},
      Row{"id_ed25519", "application/octet-stream", Kind::Binary, Kind::Binary},
  };

  Location file(std::string_view name) { return Location::fromPath("/srv/files/" + std::string(name)); }

  void everyRow() {
    for (const auto& row : kRows) {
      const auto with = luciole::columnPreviewKind(file(row.name), row.type, true, true, {});
      const auto without = luciole::columnPreviewKind(file(row.name), row.type, true, false, {});
      if (with != row.withPlayback || without != row.withoutPlayback) {
        std::println("{} ({}): {} and {}", row.name, row.type, static_cast<int>(with), static_cast<int>(without));
      }
      TEST_CHECK(with == row.withPlayback);
      TEST_CHECK(without == row.withoutPlayback);
    }
  }

  // A document shows its text whatever the Archive-Like Files setting says, as a table does; a plain archive follows
  // it.
  void documentsIgnoreTheArchiveSetting() {
    luciole::ArchiveContainerSet everything;
    everything.set();
    for (const auto& name : {"letter.docx", "notes.odt", "form.dotx", "form.ott"}) {
      TEST_CHECK(luciole::columnPreviewKind(file(name), "", true, true, everything) == Kind::Document);
      TEST_CHECK(luciole::columnPreviewKind(file(name), "", true, true, {}) == Kind::Document);
    }
    TEST_CHECK(luciole::columnPreviewKind(file("book.xlsx"), "", true, true, everything) == Kind::Table);
    TEST_CHECK(luciole::columnPreviewKind(file("pack.zip"), "application/zip", true, true, {}) == Kind::Archive);
    TEST_CHECK(luciole::columnPreviewKind(file("app.epub"), "", true, true, everything) == Kind::Archive);
    // Not local, or not a regular file: the page's own preview.
    TEST_CHECK(luciole::columnPreviewKind(file("letter.docx"), "", false, true, {}) == Kind::Still);
    TEST_CHECK(
        luciole::columnPreviewKind(Location::fromUri("trash:///letter.docx"), "", true, true, {}) == Kind::Still
    );
  }

  void documentBadges() {
    luciole::formats::StyledDocument document;
    TEST_CHECK(luciole::documentBadge(document) == "Empty");
    document.blocks.emplace_back();
    TEST_CHECK(luciole::documentBadge(document).empty());
    for (const bool* flag :
         {&document.bytesCapped, &document.linesCapped, &document.widthCapped, &document.parserCapped}) {
      auto cut = document;
      cut.bytesCapped = flag == &document.bytesCapped;
      cut.linesCapped = flag == &document.linesCapped;
      cut.widthCapped = flag == &document.widthCapped;
      cut.parserCapped = flag == &document.parserCapped;
      TEST_CHECK(luciole::documentBadge(cut) == "Truncated");
    }
    using luciole::DocumentFailure;
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::Unreadable) == "Read error");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::NotLocal) == "Read error");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::TooLarge) == "Too large");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::Protected) == "Password needed");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::Empty) == "Empty");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::PrivateKey) == "Private key");
    TEST_CHECK(luciole::documentFailureBadge(DocumentFailure::Cancelled).empty());
    TEST_CHECK(luciole::isProblemBadge("Read error") && !luciole::isProblemBadge("Password needed"));
  }

  // Compressed tarballs are listed only where the reader can unpack their filter.
  void compressedArchivesFollowTheReader() {
    const auto kind = luciole::columnPreviewKind(file("pack.tar.gz"), "application/x-compressed-tar", true, true, {});
    const bool gzip = luciole::archiveCompressionAvailable(luciole::ArchiveCompression::Gzip);
    TEST_CHECK(kind == (gzip ? Kind::Archive : Kind::Still));
  }

  // Folders, devices and files that are not local keep the page's own preview.
  void onlyLocalRegularFiles() {
    TEST_CHECK(luciole::columnPreviewKind(file("notes.txt"), "text/plain", false, true, {}) == Kind::Still);
    TEST_CHECK(luciole::columnPreviewKind(file("pack.zip"), "inode/directory", false, true, {}) == Kind::Still);
    const auto remote = Location::fromUri("trash:///notes.txt");
    TEST_CHECK(!remote.nativePath());
    TEST_CHECK(luciole::columnPreviewKind(remote, "text/plain", true, true, {}) == Kind::Still);
    TEST_CHECK(luciole::columnPreviewKind(Location::fromPath("/"), "inode/directory", true, true, {}) == Kind::Still);
    // A PDF is paged only when it is a local regular file.
    TEST_CHECK(luciole::columnPreviewKind(file("paper.pdf"), "application/pdf", false, true, {}) == Kind::Still);
    TEST_CHECK(
        luciole::columnPreviewKind(Location::fromUri("trash:///paper.pdf"), "application/pdf", true, true, {})
        == Kind::Still
    );
  }

  void factsLine() {
    TEST_CHECK(factsText({}).empty());
    TEST_CHECK(factsText({.bytes = 0}) == "0 bytes");
    TEST_CHECK(factsText({.bytes = 3072}) == "3.0\u00A0KiB");
    // 2026-11-18 09:30:00 UTC; the test runs in UTC.
    TEST_CHECK(factsText({.bytes = 1, .modified = 1'794'994'200}) == "1 byte · 2026-11-18 09:30");
    // the clock follows the time format setting, as the side preview's does
    TEST_CHECK(
        factsText({.bytes = 1, .modified = 1'794'994'200}, luciole::TimeFormat::Hour12) == "1 byte · 2026-11-18 9:30 AM"
    );
    TEST_CHECK(factsText({.lines = 1}) == "1 line");
    TEST_CHECK(factsText({.lines = 12'000}) == "12,000 lines");
    TEST_CHECK(factsText({.bytes = 8, .lines = 2, .encoding = "UTF-16 LE"}) == "8 bytes · UTF-16 LE · 2 lines");
    TEST_CHECK(factsText({.cells = {{1, 1}}}) == "1 row, 1 column");
    TEST_CHECK(factsText({.cells = {{2500, 4}}}) == "2,500 rows, 4 columns");
    TEST_CHECK(factsText({.entries = 1}) == "1 entry");
    TEST_CHECK(factsText({.entries = 30}) == "30 entries");
    TEST_CHECK(factsText({.pages = 1}) == "1 page");
    TEST_CHECK(factsText({.bytes = 5, .pages = 2100}) == "5 bytes · 2,100 pages");
    TEST_CHECK(factsText({.pixels = {{640, 480}}}) == "640 × 480");
    TEST_CHECK(factsText({.seconds = 65.4}) == "1:05");
    TEST_CHECK(factsText({.seconds = 3723}) == "1:02:03");
    TEST_CHECK(factsText({.triangles = 1}) == "1 triangle");
    TEST_CHECK(factsText({.triangles = 1'000'000}) == "1,000,000 triangles");
    TEST_CHECK(factsText({.bytes = 2048, .lines = 3, .triangles = 12}) == "2.0\u00A0KiB · 3 lines · 12 triangles");
    // Values that cannot be shown are left out.
    for (const double bad : {-1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
      TEST_CHECK(factsText({.seconds = bad}).empty());
    }
    TEST_CHECK(factsText({.pixels = {{0, 480}}}).empty());
    // A date past year 9999, or past 63 bits, reads as unknown.
    TEST_CHECK(factsText({.modified = 253'402'300'800}) == "Unknown");
    TEST_CHECK(factsText({.bytes = 1, .modified = std::numeric_limits<std::uint64_t>::max()}) == "1 byte · Unknown");
    TEST_CHECK(factsText({.modified = std::numeric_limits<std::int64_t>::max()}) == "Unknown");
  }

  void archiveListing() {
    // A folder the archive stores carries its own mode; one the reader adds for a member's path keeps the default.
    const auto entry = [](std::string path, std::optional<std::uint64_t> size, bool folder, bool stored = true) {
      luciole::ArchiveEntry made;
      made.path = std::move(path);
      made.size = size;
      made.kind = folder ? luciole::ArchiveEntryKind::Directory : luciole::ArchiveEntryKind::File;
      if (folder && stored) {
        made.mode = 0755;
      }
      return made;
    };
    const auto empty = [] {
      return luciole::ArchiveCatalog{
          .source = file("pack.zip"),
          .stamp = {},
          .format = {},
          .entries = {},
          .expandedBytes = 0,
          .encrypted = false,
          .compression = {},
          .archiveBytes = 0,
          .single = false
      };
    };
    auto catalog = empty();
    catalog.entries.push_back(entry("docs/", std::nullopt, true));
    catalog.entries.push_back(entry("docs/a.txt", 3072, false));
    catalog.entries.push_back(entry("unknown.bin", std::nullopt, false));
    catalog.entries.push_back(entry("line\nbreak", 1, false));
    catalog.entries.push_back(entry("lib", 0, true)); // catalogs name folders without the slash
    const auto grid = luciole::archiveGrid(catalog);
    TEST_CHECK(grid.rowCount == 5 && grid.columnCount == 2);
    TEST_CHECK((grid.columnNames == std::vector<std::string>{"Name", "Size"}));
    TEST_CHECK(luciole::formats::gridCellText(grid, 0, 0) == "docs/");
    TEST_CHECK(luciole::formats::gridCellText(grid, 0, 1).empty());
    TEST_CHECK(luciole::formats::gridCellText(grid, 1, 0) == "docs/a.txt");
    TEST_CHECK(luciole::formats::gridCellText(grid, 1, 1) == "3.0\u00A0KiB");
    TEST_CHECK(luciole::formats::gridCellKind(grid, 1, 1) == luciole::formats::GridCellKind::Number);
    TEST_CHECK(luciole::formats::gridCellText(grid, 2, 1).empty());
    TEST_CHECK(luciole::formats::gridCellText(grid, 3, 0) == "line break"); // one line per cell
    TEST_CHECK(luciole::formats::gridCellText(grid, 4, 0) == "lib/");
    TEST_CHECK(luciole::formats::gridCellText(grid, 4, 1).empty());
    TEST_CHECK(!grid.truncated);
    TEST_CHECK(luciole::archiveMemberCount(catalog) == 5);

    // Only the archive's own members are listed and counted, not the folders the reader adds for their paths.
    auto loose = empty();
    loose.entries.push_back(entry("docs", std::nullopt, true));
    loose.entries.push_back(entry("docs/readme.txt", 14, false));
    loose.entries.push_back(entry("src", std::nullopt, true, false));
    loose.entries.push_back(entry("src/main.cpp", 5000, false));
    loose.entries.push_back(entry("data.bin", 70000, false));
    const auto members = luciole::archiveGrid(loose);
    TEST_CHECK(members.rowCount == 4 && luciole::archiveMemberCount(loose) == 4);
    TEST_CHECK(luciole::formats::gridCellText(members, 1, 0) == "docs/readme.txt");
    TEST_CHECK(luciole::formats::gridCellText(members, 2, 0) == "src/main.cpp");
    TEST_CHECK(luciole::formats::gridCellText(members, 3, 0) == "data.bin");

    auto large = empty();
    large.entries.resize(luciole::formats::kMaxGridRows + 5, entry("f", 1, false));
    const auto cut = luciole::archiveGrid(large);
    TEST_CHECK(cut.rowCount == luciole::formats::kMaxGridRows);
    TEST_CHECK(cut.truncated && cut.rowsCut);
    TEST_CHECK(luciole::archiveMemberCount(large) == luciole::formats::kMaxGridRows + 5);
    // Added folders ahead of the members do not take rows from them.
    auto deep = empty();
    deep.entries.resize(luciole::formats::kMaxGridRows, entry("d", std::nullopt, true, false));
    deep.entries.push_back(entry("d/f", 1, false));
    const auto deepGrid = luciole::archiveGrid(deep);
    TEST_CHECK(deepGrid.rowCount == 1 && !deepGrid.truncated);
    TEST_CHECK(luciole::formats::gridCellText(deepGrid, 0, 0) == "d/f");

    const auto none = empty();
    TEST_CHECK(luciole::archiveGrid(none).rowCount == 0 && luciole::archiveMemberCount(none) == 0);
  }

  void archiveRefusals() {
    using luciole::FileErrorKind;
    const auto said = [](FileErrorKind kind, std::string message) {
      return luciole::archiveRefusal({.kind = kind, .message = std::move(message)});
    };
    // The reader's own sentences, where they name what the archive needs.
    TEST_CHECK(said(FileErrorKind::Unavailable, std::string(kSevenZipNeeded)) == kSevenZipNeeded);
    TEST_CHECK(said(FileErrorKind::Unsupported, std::string(kMultipartRar)) == kMultipartRar);
    // The catalog sentences of the reader that name a bound are recognized by their keys alone, whatever words they
    // use.
    TEST_CHECK(luciole::archiveLimitKeys().size() == 25);
    for (const char* key : luciole::archiveLimitKeys()) {
      TEST_CHECK(!i18n::tr(key).starts_with("!!") && luciole::archiveLimitSentence(i18n::tr(key)));
    }
    TEST_CHECK(!luciole::archiveLimitSentence("Archive has an empty file name."));
    TEST_CHECK(!luciole::archiveLimitSentence(i18n::tr("archive.entry.empty-name")));
    // A limit says the archive is too large.
    constexpr std::string_view kTooLarge = "This archive is too large to list.";
    TEST_CHECK(said(FileErrorKind::Unsupported, "Archive has too many entries.") == kTooLarge);
    TEST_CHECK(said(FileErrorKind::Unsupported, "The archive provider output exceeds its limit.") == kTooLarge);
    TEST_CHECK(said(FileErrorKind::Unsupported, "RAR trailing headers exceed the metadata limit.") == kTooLarge);
    TEST_CHECK(said(FileErrorKind::Unsupported, "Archive exceeds the expanded-size limit.") == kTooLarge);
    TEST_CHECK(said(FileErrorKind::Unsupported, "The ar archive's long-name table is too large.") == kTooLarge);
    TEST_CHECK(said(FileErrorKind::Unsupported, "Archive paths are too deep.") == kTooLarge);
    // Any other reason is the reader's own business.
    constexpr std::string_view kUnreadable = "This archive could not be read.";
    TEST_CHECK(said(FileErrorKind::Unavailable, "Could not start the archive provider.") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Unavailable, "The 7-Zip command path must be absolute.") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Unsupported, "Archive data exceeds its expected size.") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Unsupported, "Archive hard-link chain is too deep.") == kUnreadable);
    // A sentence is a bound by its key, never by the words it holds.
    TEST_CHECK(said(FileErrorKind::Unsupported, "Something exceeds a limit.") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Unsupported, "Too many cooks, too large a pot.") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Unsupported, "") == kUnreadable);
    TEST_CHECK(said(FileErrorKind::Other, "Input/output error") == kUnreadable);
    // Other kinds say what happened in the same voice.
    TEST_CHECK(said(FileErrorKind::Missing, "No such file") == "This archive, or a part of it, is missing.");
    TEST_CHECK(said(FileErrorKind::Denied, "Permission denied") == "This archive cannot be opened.");
    TEST_CHECK(said(FileErrorKind::Changed, {}) == "This archive changed while it was read.");
    TEST_CHECK(
        said(FileErrorKind::InvalidArgument, "Archive has an invalid hard-link target.")
        == "This archive is damaged, so its entries are not listed."
    );
  }

  // The short label beside a refusal or a cut, in the words of the side preview's badge ("Truncated", "Empty").
  void badges() {
    using luciole::FileErrorKind;
    const auto archive = [](FileErrorKind kind, std::string message) {
      return luciole::archiveBadge({.kind = kind, .message = std::move(message)});
    };
    TEST_CHECK(archive(FileErrorKind::Unsupported, "Archive has too many entries.") == "Too large");
    TEST_CHECK(archive(FileErrorKind::Unsupported, "Archive paths are too deep.") == "Too large");
    TEST_CHECK(archive(FileErrorKind::Unavailable, std::string(kSevenZipNeeded)) == "Needs a tool");
    TEST_CHECK(archive(FileErrorKind::Unsupported, std::string(kMultipartRar)) == "Unsupported");
    TEST_CHECK(archive(FileErrorKind::Other, "Input/output error") == "Read error");
    TEST_CHECK(archive(FileErrorKind::Unsupported, "") == "Read error");
    TEST_CHECK(archive(FileErrorKind::Missing, {}) == "Missing part");
    TEST_CHECK(archive(FileErrorKind::Denied, {}) == "No access");
    TEST_CHECK(archive(FileErrorKind::Changed, {}) == "File changed");
    TEST_CHECK(archive(FileErrorKind::InvalidArgument, {}) == "Damaged");
    TEST_CHECK(archive(FileErrorKind::NameTooLong, {}) == "Damaged");

    using luciole::TextDocument;
    using luciole::TextDocumentState;
    const auto text = [](TextDocumentState state, std::uint64_t bytes = 10) {
      TextDocument document;
      document.state = state;
      document.facts.bytes = bytes;
      document.facts.lines = bytes > 0 ? 1 : 0;
      return luciole::textBadge(document);
    };
    TEST_CHECK(text(TextDocumentState::Shown).empty());
    TEST_CHECK(text(TextDocumentState::Shown, 0) == "Empty");
    TEST_CHECK(text(TextDocumentState::Cut) == "Truncated");
    TEST_CHECK(text(TextDocumentState::NotText) == "Not UTF-8 text");
    TEST_CHECK(text(TextDocumentState::NotText, 0) == "Empty"); // a zero-byte picture or sound file
    TEST_CHECK(text(TextDocumentState::PrivateKey) == "Private key");
    TEST_CHECK(text(TextDocumentState::Container) == "Key container");
    TEST_CHECK(text(TextDocumentState::Unreadable) == "Read error");
    TEST_CHECK(text(TextDocumentState::NotInEncoding) == "Wrong encoding");
    TEST_CHECK(text(TextDocumentState::Changed) == "File changed");
    TEST_CHECK(text(TextDocumentState::Cancelled).empty());
    luciole::formats::TableGrid grid;
    grid.rowCount = 5;
    grid.columnCount = 2;
    TEST_CHECK(luciole::tableBadge(grid).empty());
    grid.rowsCut = true;
    TEST_CHECK(luciole::tableBadge(grid) == "Truncated");
    grid.rowsCut = false;
    grid.truncated = true;
    TEST_CHECK(luciole::tableBadge(grid) == "Truncated");
    grid.rowCount = 0;
    TEST_CHECK(luciole::tableBadge(grid) == "Empty");
    TEST_CHECK(luciole::isProblemBadge("Read error") && luciole::isProblemBadge("Damaged"));
    TEST_CHECK(!luciole::isProblemBadge("Truncated") && !luciole::isProblemBadge("Empty"));
  }
} // namespace

int main() {
  g_setenv("TZ", "UTC", TRUE);
  everyRow();
  documentsIgnoreTheArchiveSetting();
  documentBadges();
  compressedArchivesFollowTheReader();
  onlyLocalRegularFiles();
  factsLine();
  archiveListing();
  archiveRefusals();
  badges();
  std::println("column-preview-kind: {} rows checked", kRows.size());
  return 0;
}
