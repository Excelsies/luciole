#pragma once

#include "formats/styled_text.h"
#include "formats/table_grid.h"
#include "fs/archive_container_types.h"
#include "fs/file_error.h"
#include "fs/location.h"
#include "imaging/text_document_loader.h"
#include "model/directory_options.h"
#include "thumbnails/document_preview.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace luciole {
  struct ArchiveCatalog;

  // How a Workbench column previews a file.
  enum class ColumnPreviewKind : std::uint8_t {
    Still,     // the page's own preview over the slot: font sheets and everything else
    Picture,   // a still image, raster or vector, decoded by the preview decoder
    Text,      // text, code, JSON, YAML, TOML, INI, XML, diffs and Markdown, drawn as colored lines
    Table,     // CSV, TSV, XLSX and ODS
    Document,  // Word and OpenDocument text: its text on the page card, read only
    Animation, // a GIF, PNG, APNG, WebP or AVIF: played when its frames move, else shown as a Picture
    Media,     // video and audio, played, with the still as the poster
    Mesh,      // a 3D model to turn
    Archive,   // the archive's entries with their sizes
    Binary,    // a file of unknown type: its text when the bytes read as text, else the bytes in hex
    Pdf,       // every page of a PDF, rendered as it comes into view, with the Details card after the last
    Sniffed,   // a type nothing names: its text when the bytes read as text, else the page's own preview
    Notice,    // a format known by name that this build cannot show: a sentence and a badge
    Link,      // a local symbolic link: its target's content, or the page's own card where there is no file
  };

  // The kind for `file`, a regular file when `regular`, of content type `contentType` (empty when unknown).
  // `playback` says the build plays video and audio. First match: anything but a local regular file is Still; a
  // CSV, TSV, XLSX or ODS by type or name is Table; a Word or OpenDocument text by type or name is Document, whether or
  // not `openAsArchive` has it, as a table is; an STL, OBJ, PLY, glTF or GLB name is Mesh; a 3D or picture format
  // known by name only (unsupportedFormatNotice) is Notice; an archive the archive reader opens, or an archive
  // container `openAsArchive` has, is Archive; GIF, PNG, APNG, WebP and AVIF are Animation; an empty file is Binary; a
  // playlist is Text, whatever audio type it has; video and audio, by type or by name, are Media with playback and
  // Still without; a PDF by type is Pdf; other images are Picture; text by type or by name is Text; an unknown or empty
  // type is Binary; a type that is not a known binary one (an office, font or executable type) is Sniffed; anything
  // else is Still. Where the type is not enough the loaders check the bytes: an image whose frames do not move, and
  // private key material, which is never shown.
  ColumnPreviewKind columnPreviewKind(
      const Location& file, std::string_view contentType, bool regular, bool playback,
      const ArchiveContainerSet& openAsArchive
  );
  // The same, as it was before a Notice could be a kind: what a file is when its bytes do not confirm its notice.
  ColumnPreviewKind columnPreviewKindWithoutNotice(
      const Location& file, std::string_view contentType, bool regular, bool playback,
      const ArchiveContainerSet& openAsArchive
  );

  // What a column preview knows of its file; a fact is left out while unknown.
  struct ColumnPreviewFacts {
    std::optional<std::uint64_t> bytes = std::nullopt;
    std::optional<std::uint64_t> modified = std::nullopt; // seconds since the epoch
    std::optional<std::size_t> lines = std::nullopt;      // of text
    // Of text that is not UTF-8, as "UTF-16 LE"; else empty.
    std::string encoding = {}; // NOLINT(readability-redundant-member-init)
    // The converter's name of that encoding ("WINDOWS-1252"), which an editor reads and writes the file in; empty with
    // `encoding`.
    std::string charset = {}; // NOLINT(readability-redundant-member-init)
    std::optional<std::pair<std::size_t, std::size_t>> cells = std::nullopt; // rows and columns of a table
    std::optional<std::size_t> entries = std::nullopt;                       // of an archive
    std::optional<std::size_t> pages = std::nullopt;                         // of a PDF
    std::optional<std::pair<int, int>> pixels = std::nullopt;                // width and height
    std::optional<double> seconds = std::nullopt;                            // playing time
    std::optional<std::size_t> triangles = std::nullopt;
    bool operator==(const ColumnPreviewFacts&) const = default;
  };

  // The facts in one line, in the order of the struct, joined by " · ": "3.0 KiB · 2026-11-18 09:30 · 120
  // lines" or "3.0 KiB · 120 lines · UTF-16 LE". Sizes are written as the list writes them, the date in local time
  // with the 24 hour or 12 hour clock of `timeFormat`, counts with thousands separators and times as m:ss or h:mm:ss.
  // Values that cannot be shown (a negative or non-finite time, an empty picture) are left out; a date that local
  // time cannot hold (past year 9999) reads as unknown, as everywhere else.
  std::string columnPreviewFactsText(const ColumnPreviewFacts& facts, TimeFormat timeFormat);

  // The entries the archive itself holds, leaving out the folders the reader adds for its members' paths. Such a
  // folder keeps ArchiveEntry's default mode, while a folder the archive stores carries its own.
  std::size_t archiveMemberCount(const ArchiveCatalog& catalog);

  // The archive's own entries in the catalog's order as a table with the columns Name and Size: the path inside the
  // archive, a folder's ending in '/', and the size where the archive states one. At most formats::kMaxGridRows
  // rows; more members mark the grid cut.
  formats::TableGrid archiveGrid(const ArchiveCatalog& catalog);

  // The sentence an archive preview shows when the reader refuses it: the reader's own words only where they name
  // what the archive needs (the 7-Zip command, or a multipart or encrypted RAR), "This archive is too large to
  // list." for a limit, and otherwise what went wrong by kind, in the words of the other previews.
  std::string archiveRefusal(const FileError& error);

  // The catalog keys of the reader's sentences that say an archive is past a bound, and whether `message` is one of
  // those sentences in the language in use.
  std::span<const char* const> archiveLimitKeys();
  bool archiveLimitSentence(std::string_view message);

  // The short label the preview's header shows for what archiveRefusal says in a sentence, in the words of the side
  // preview's status badge: "Too large", "Needs a tool", "Unsupported", "Read error", "Missing part", "No access",
  // "File changed" or "Damaged".
  std::string archiveBadge(const FileError& error);
  // The label for a text document that is cut, empty, not text, refused or unread; empty for text shown whole.
  std::string textBadge(const TextDocument& document);
  // "Empty" for a table without cells, "Truncated" for one cut short; otherwise empty.
  std::string tableBadge(const formats::TableGrid& table);
  // "Empty" for a document without text, "Truncated" for one cut at a limit; otherwise empty.
  std::string documentBadge(const formats::StyledDocument& document);
  // The label for a document that shows no text; empty for a cancelled read.
  std::string documentFailureBadge(DocumentFailure failure);
  // The labels that say something went wrong show in the error color.
  bool isProblemBadge(std::string_view badge);
} // namespace luciole
