#include "ui/workbench/column_preview_content.h"

#include "formats/file_kind.h"
#include "fs/archive_container.h"
#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "operations/archive_service.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/font_facts.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/named_media.h"
#include "thumbnails/table_loader.h"
#include "ui/workbench/column_preview_notice.h"
#include "workbench/format.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <glib.h>
#include <memory>
#include <vector>

namespace luciole {
  namespace {
    using namespace std::string_view_literals;

    constexpr auto kAnimatedTypes =
        std::array{"image/gif"sv, "image/apng"sv, "image/png"sv, "image/webp"sv, "image/avif"sv};

    constexpr auto kEmptyType = "application/x-zerosize"sv;

    // What GIO reports when nothing names the type.
    constexpr auto kUnknownTypes = std::array{""sv, "application/octet-stream"sv, kEmptyType};

    // Playlists, which the system types as audio though they hold text.
    constexpr auto kPlaylistTypes = std::array{
        "audio/x-mpegurl"sv,
        "audio/mpegurl"sv,
        "audio/x-scpls"sv,
        "audio/x-ms-asx"sv,
        "application/vnd.apple.mpegurl"sv,
    };

    // Types known to hold binary data the page's own preview shows, which the bytes are not checked for text.
    constexpr auto kBinaryTypes = std::array{
        "application/x-executable"sv, "application/x-pie-executable"sv,
        "application/x-sharedlib"sv,  "application/x-object"sv,
        "application/rtf"sv,          "application/x-sqlite3"sv,
    };
    constexpr auto kBinaryPrefixes = std::array{"application/vnd."sv, "application/x-font"sv, "font/"sv, "inode/"sv};

    constexpr auto kSeparator = " · "sv;

    constexpr auto kArchiveUnreadable = "This archive could not be read."sv;
    // The reader's catalog sentences that say the archive is past a bound.
    constexpr auto kLimitKeys = std::array{
        "operations.archive-input.archive-exceeded-its-input-work-limit",
        "operations.archive-input.archive-exceeds-seekable-input-size-limit",
        "operations.archive-input.archive-is-empty-special-or-exceeds",
        "operations.archive-provider-process.archive-provider-output-exceeds-its-limit",
        "operations.archive-rar-input.rar-has-too-many-trailing-headers",
        "operations.archive-rar-input.rar-member-headers-exceed-metadata-limit",
        "operations.archive-rar-input.rar-trailing-headers-exceed-metadata-limit",
        "operations.archive-reader.archive-contents-exceed-metadata-limit",
        "operations.archive-reader.archive-data-exceeds-its-output-limit",
        "operations.archive-reader.archive-exceeds-its-expanded-size-limit",
        "operations.archive-reader.archive-file-size-is-inconsistent-or",
        "operations.archive-reader.archive-hard-links-exceed-expanded-size",
        "operations.archive-reader.compressed-archive-exceeds-its-decoded-container",
        "operations.archive-sevenzip.7-zip-command-could-not-extract",
        "operations.archive-sevenzip.7z-catalog-exceeds-its-metadata-limit",
        "operations.archive-sevenzip.archive-contents-exceed-metadata-limit",
        "operations.archive-support.archive-exceeds-expanded-size-limit",
        "operations.archive-support.archive-has-too-many-entries",
        "operations.archive-support.archive-operation-exceeded-its-time-limit",
        "operations.archive-support.archive-paths-are-too-deep",
        "operations.archive-xz-input.compressed-archive-exceeds-its-decoded-container",
        "operations.archive-xz-input.xz-archive-exceeds-decoder-memory-limit",
        "operations.archive-lzma-header.lzma-archive-exceeds-decoder-memory-limit",
        "operations.archive-lzma-header.lzip-archive-exceeds-decoder-memory-limit",
    };
    // The words that mark a bound in the fork's archive sentences, which are English literals outside the catalog.
    constexpr auto kTooLarge = std::array{"limit"sv, "too many"sv, "too large"sv, "paths are too deep"sv};

    bool beyondLimit(const FileError& error) {
      return archiveLimitSentence(error.message)
          || std::ranges::any_of(kTooLarge, [&](std::string_view part) { return error.message.contains(part); });
    }

    // The reader's sentences that name what an archive needs.
    bool needsSevenZip(const FileError& error) {
      return error.message.starts_with(i18n::tr("operations.archive-sevenzip.encrypted-7z-and-rar-archives-need"));
    }

    bool needsOther(const FileError& error) {
      return needsSevenZip(error)
          || error.message.starts_with(
              i18n::tr("operations.archive-rar-input.multipart-rar-archives-are-not-supported")
          );
    }

    bool listed(std::span<const std::string_view> types, std::string_view type) {
      return std::ranges::find(types, type) != types.end();
    }

    bool knownBinary(std::string_view type) {
      return listed(kBinaryTypes, type)
          || isFontContentType(type)
          || std::ranges::any_of(kBinaryPrefixes, [&](std::string_view prefix) { return type.starts_with(prefix); });
    }

    bool text(std::string_view type, const formats::FileKind& named) {
      return named.content == formats::ContentKind::Text || isTextContentType(type);
    }

    // A name that says video or audio decides where the type is unknown or an application type that is not text or a
    // PDF (namedMedia); the other kinds keep what they are. An empty file is not media.
    bool media(std::string_view type, std::string_view name) {
      if (type == kEmptyType) {
        return false;
      }
      return type.starts_with("video/") || type.starts_with("audio/") || namedMedia(type, name) != NamedMedia::None;
    }

    std::string counted(std::size_t count, std::string_view one, std::string_view many) {
      return std::format("{} {}", workbench::countText(static_cast<double>(count)), count == 1 ? one : many);
    }

    // Local time as the side preview writes it; empty past what GLib's calendar holds.
    std::string dateText(std::uint64_t seconds) {
      if (seconds > static_cast<std::uint64_t>(G_MAXINT64)) {
        return {};
      }
      const std::unique_ptr<GDateTime, decltype(&g_date_time_unref)> date(
          g_date_time_new_from_unix_local(static_cast<gint64>(seconds)), &g_date_time_unref
      );
      if (!date) {
        return {};
      }
      const GString formatted(g_date_time_format(date.get(), "%Y-%m-%d %H:%M"));
      return formatted ? std::string(formatted.get()) : std::string{};
    }

    // m:ss below an hour, else h:mm:ss; empty for a negative, non-finite or absurd time.
    std::string durationText(double seconds) {
      constexpr double kLongest = 1e9;
      if (!std::isfinite(seconds) || seconds < 0 || seconds > kLongest) {
        return {};
      }
      const auto whole = static_cast<std::uint64_t>(seconds);
      const auto hours = whole / 3600;
      const auto minutes = (whole / 60) % 60;
      const auto rest = whole % 60;
      return hours > 0 ? std::format("{}:{:02}:{:02}", hours, minutes, rest) : std::format("{}:{:02}", minutes, rest);
    }

    // Not a folder the reader added for a member's path: those keep the default mode.
    bool member(const ArchiveEntry& entry) {
      return entry.kind != ArchiveEntryKind::Directory || entry.mode != ArchiveEntry{}.mode;
    }
  } // namespace

  std::span<const char* const> archiveLimitKeys() { return kLimitKeys; }

  bool archiveLimitSentence(std::string_view message) {
    return std::ranges::any_of(kLimitKeys, [&](const char* key) { return message == i18n::tr(key); });
  }

  namespace {
    ColumnPreviewKind kindOf(
        const Location& file, std::string_view contentType, bool regular, bool playback,
        const ArchiveContainerSet& openAsArchive, bool notices
    ) {
      const auto name = file.basename();
      if (!regular || !name || !file.nativePath()) {
        return ColumnPreviewKind::Still;
      }
      if (tableSource(*name, contentType)) {
        return ColumnPreviewKind::Table;
      }
      if (documentFormat(*name, contentType)) {
        return ColumnPreviewKind::Document;
      }
      if (meshFormat(*name)) {
        return ColumnPreviewKind::Mesh;
      }
      if (notices && formatNoticePrecedesArchive(*name) && formatNoticeMayApply(*name, contentType)) {
        return ColumnPreviewKind::Notice;
      }
      if (opensAsArchive(file, contentType, openAsArchive)) {
        return ColumnPreviewKind::Archive;
      }
      if (notices && formatNoticeMayApply(*name, contentType)) {
        return ColumnPreviewKind::Notice;
      }
      if (listed(kAnimatedTypes, contentType)) {
        return ColumnPreviewKind::Animation;
      }
      const auto named = formats::fileKind(*name);
      if (listed(kPlaylistTypes, contentType)) {
        return ColumnPreviewKind::Text;
      }
      if (media(contentType, *name)) {
        return playback ? ColumnPreviewKind::Media : ColumnPreviewKind::Still;
      }
      if (contentType == "application/pdf") {
        return ColumnPreviewKind::Pdf;
      }
      if (contentType.starts_with("image/")) {
        return ColumnPreviewKind::Picture;
      }
      if (text(contentType, named)) {
        return ColumnPreviewKind::Text;
      }
      if (listed(kUnknownTypes, contentType)) {
        return ColumnPreviewKind::Binary;
      }
      return knownBinary(contentType) ? ColumnPreviewKind::Still : ColumnPreviewKind::Sniffed;
    }

  } // namespace

  ColumnPreviewKind columnPreviewKind(
      const Location& file, std::string_view contentType, bool regular, bool playback,
      const ArchiveContainerSet& openAsArchive
  ) {
    return kindOf(file, contentType, regular, playback, openAsArchive, true);
  }

  ColumnPreviewKind columnPreviewKindWithoutNotice(
      const Location& file, std::string_view contentType, bool regular, bool playback,
      const ArchiveContainerSet& openAsArchive
  ) {
    return kindOf(file, contentType, regular, playback, openAsArchive, false);
  }

  std::string columnPreviewFactsText(const ColumnPreviewFacts& facts) {
    std::vector<std::string> parts;
    if (facts.bytes) {
      parts.push_back(workbench::sizeText(static_cast<double>(*facts.bytes)));
    }
    // Before the date, which the line gives up first when it is cut.
    parts.push_back(facts.encoding);
    if (facts.modified) {
      parts.push_back(dateText(*facts.modified));
    }
    if (facts.lines) {
      parts.push_back(counted(*facts.lines, "line", "lines"));
    }
    if (facts.cells) {
      parts.push_back(
          counted(facts.cells->first, "row", "rows") + ", " + counted(facts.cells->second, "column", "columns")
      );
    }
    if (facts.entries) {
      parts.push_back(counted(*facts.entries, "entry", "entries"));
    }
    if (facts.pages) {
      parts.push_back(counted(*facts.pages, "page", "pages"));
    }
    if (facts.pixels && facts.pixels->first > 0 && facts.pixels->second > 0) {
      parts.push_back(std::format("{} × {}", facts.pixels->first, facts.pixels->second));
    }
    if (facts.seconds) {
      parts.push_back(durationText(*facts.seconds));
    }
    if (facts.triangles) {
      parts.push_back(counted(*facts.triangles, "triangle", "triangles"));
    }
    std::string line;
    for (const auto& part : parts) {
      if (part.empty()) {
        continue;
      }
      if (!line.empty()) {
        line += kSeparator;
      }
      line += part;
    }
    return line;
  }

  std::size_t archiveMemberCount(const ArchiveCatalog& catalog) {
    return static_cast<std::size_t>(std::ranges::count_if(catalog.entries, member));
  }

  formats::TableGrid archiveGrid(const ArchiveCatalog& catalog) {
    formats::TableGridBuilder builder(archiveMemberCount(catalog), 2);
    std::size_t row = 0;
    // Bounded by the catalog's entries.
    for (const auto& entry : catalog.entries) {
      if (row == builder.rowCount()) {
        break;
      }
      if (!member(entry)) {
        continue;
      }
      const bool folder = entry.kind == ArchiveEntryKind::Directory;
      const auto name = folder && !entry.path.ends_with('/') ? entry.path + '/' : entry.path;
      (void)builder.set(row, 0, formats::GridCellKind::Text, formats::gridText(name));
      if (entry.size && !folder) {
        (void)builder.set(row, 1, formats::GridCellKind::Number, workbench::sizeText(static_cast<double>(*entry.size)));
      }
      ++row;
    }
    auto grid = builder.finish();
    grid.columnNames = {"Name", "Size"};
    return grid;
  }

  std::string archiveRefusal(const FileError& error) {
    switch (error.kind) {
    case FileErrorKind::Unsupported:
    case FileErrorKind::Unavailable:
      if (needsOther(error)) {
        return error.message;
      }
      if (beyondLimit(error)) {
        return "This archive is too large to list.";
      }
      return std::string(kArchiveUnreadable);
    case FileErrorKind::Missing:
      return "This archive, or a part of it, is missing.";
    case FileErrorKind::Denied:
      return "This archive cannot be opened.";
    case FileErrorKind::Changed:
      return "This archive changed while it was read.";
    case FileErrorKind::InvalidArgument:
    case FileErrorKind::NameTooLong:
      return "This archive is damaged, so its entries are not listed.";
    default:
      return std::string(kArchiveUnreadable);
    }
  }

  std::string archiveBadge(const FileError& error) {
    switch (error.kind) {
    case FileErrorKind::Unsupported:
    case FileErrorKind::Unavailable:
      if (needsSevenZip(error)) {
        return "Needs a tool";
      }
      if (needsOther(error)) {
        return "Unsupported";
      }
      if (beyondLimit(error)) {
        return "Too large";
      }
      return "Read error";
    case FileErrorKind::Missing:
      return "Missing part";
    case FileErrorKind::Denied:
      return "No access";
    case FileErrorKind::Changed:
      return "File changed";
    case FileErrorKind::InvalidArgument:
    case FileErrorKind::NameTooLong:
      return "Damaged";
    default:
      return "Read error";
    }
  }

  std::string textBadge(const TextDocument& document) {
    switch (document.state) {
    case TextDocumentState::Shown:
      return isEmptyText(document.facts) ? "Empty" : "";
    case TextDocumentState::Cut:
      return "Truncated";
    case TextDocumentState::NotText:
      return document.facts.bytes == 0 ? "Empty" : "Not UTF-8 text";
    case TextDocumentState::PrivateKey:
      return "Private key";
    case TextDocumentState::Container:
      return "Key container";
    case TextDocumentState::Unreadable:
      return "Read error";
    case TextDocumentState::Changed:
      return "File changed";
    case TextDocumentState::Cancelled:
      break;
    }
    return "";
  }

  std::string tableBadge(const formats::TableGrid& table) {
    if (table.rowCount == 0 || table.columnCount == 0) {
      return "Empty";
    }
    return table.rowsCut || table.columnsCut || table.truncated ? "Truncated" : "";
  }

  std::string documentBadge(const formats::StyledDocument& document) {
    if (document.blocks.empty()) {
      return "Empty";
    }
    return document.truncated() ? "Truncated" : "";
  }

  std::string documentFailureBadge(DocumentFailure failure) {
    switch (failure) {
    case DocumentFailure::TooLarge:
      return "Too large";
    case DocumentFailure::Protected:
      return "Password needed";
    case DocumentFailure::Empty:
      return "Empty";
    case DocumentFailure::PrivateKey:
      return "Private key";
    case DocumentFailure::Cancelled:
      return "";
    case DocumentFailure::Unreadable:
    case DocumentFailure::NotLocal:
      break;
    }
    return "Read error";
  }

  bool isProblemBadge(std::string_view badge) {
    constexpr auto kProblems =
        std::array{"Read error"sv, "Damaged"sv, "No access"sv, "Missing part"sv, "Cannot play"sv};
    return listed(kProblems, badge);
  }
} // namespace luciole
