#include "ui/workbench/column_preview_content.h"

#include "browser/time_format.h"
#include "formats/file_kind.h"
#include "fs/archive_container.h"
#include "i18n/i18n.h"
#include "imaging/own_picture_type.h"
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

    constexpr auto kArchiveUnreadableKey = "preview.archive.read-failed";
    // The reader's catalog sentences that say the archive is past a bound.
    constexpr auto kLimitKeys = std::array{
        "archive.input.work-limit",           "archive.input.seekable-size-limit",
        "archive.input.size-invalid",         "archive.provider.output-limit",
        "archive.rar.too-many-trailers",      "archive.rar.member-metadata-limit",
        "archive.rar.trailer-metadata-limit", "archive.reader.metadata-limit",
        "archive.reader.output-limit",        "archive.reader.expanded-size-limit",
        "archive.entry.size-inconsistent",    "archive.hard-link.size-limit",
        "archive.reader.container-limit",     "archive.sevenzip.extract-limit",
        "archive.sevenzip.catalog-limit",     "archive.sevenzip.metadata-limit",
        "archive.error.expanded-size-limit",  "archive.error.too-many-entries",
        "archive.error.time-limit",           "archive.path.too-deep",
        "archive.xz.container-limit",         "archive.xz.memory-limit",
        "archive.lzma.memory-limit",          "archive.lzip.memory-limit",
        "archive.ar.name-table-limit",
    };

    bool beyondLimit(const FileError& error) { return archiveLimitSentence(error.message); }

    // The reader's sentences that name what an archive needs.
    bool needsSevenZip(const FileError& error) {
      return error.message.starts_with(i18n::tr("archive.sevenzip.command-required"));
    }

    bool needsOther(const FileError& error) {
      return needsSevenZip(error) || error.message.starts_with(i18n::tr("archive.rar.multipart-unsupported"));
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

    // "1 line", "2,000 lines": one complete sentence for one and another for many, the digits grouped.
    std::string counted(std::size_t count, const char* oneKey, const char* manyKey) {
      return i18n::tr(count == 1 ? oneKey : manyKey, "count", workbench::countText(static_cast<double>(count)));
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
      if (ownPictureType(contentType, *name)) {
        return ColumnPreviewKind::Picture;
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

  std::string columnPreviewFactsText(const ColumnPreviewFacts& facts, TimeFormat timeFormat) {
    std::vector<std::string> parts;
    if (facts.bytes) {
      parts.push_back(workbench::sizeText(static_cast<double>(*facts.bytes)));
    }
    // Before the date, which the line gives up first when it is cut.
    parts.push_back(facts.encoding);
    if (facts.modified) {
      parts.push_back(formatExactTimestamp(*facts.modified, timeFormat));
    }
    if (facts.lines) {
      parts.push_back(counted(*facts.lines, "preview.facts.lines", "preview.facts.lines-plural"));
    }
    if (facts.cells) {
      parts.push_back(
          counted(facts.cells->first, "preview.facts.rows", "preview.facts.rows-plural")
          + ", "
          + counted(facts.cells->second, "preview.facts.columns", "preview.facts.columns-plural")
      );
    }
    if (facts.entries) {
      parts.push_back(counted(*facts.entries, "preview.facts.entries", "preview.facts.entries-plural"));
    }
    if (facts.pages) {
      parts.push_back(counted(*facts.pages, "preview.facts.pages", "preview.facts.pages-plural"));
    }
    if (facts.pixels && facts.pixels->first > 0 && facts.pixels->second > 0) {
      parts.push_back(std::format("{} × {}", facts.pixels->first, facts.pixels->second));
    }
    if (facts.seconds) {
      parts.push_back(durationText(*facts.seconds));
    }
    if (facts.triangles) {
      parts.push_back(counted(*facts.triangles, "preview.facts.triangles", "preview.facts.triangles-plural"));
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
    grid.columnNames = {i18n::tr("common.name"), i18n::tr("common.size")};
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
        return i18n::tr("preview.archive.too-large");
      }
      return i18n::tr(kArchiveUnreadableKey);
    case FileErrorKind::Missing:
      return i18n::tr("preview.archive.missing");
    case FileErrorKind::Denied:
      return i18n::tr("preview.archive.open-failed");
    case FileErrorKind::Changed:
      return i18n::tr("preview.archive.changed");
    case FileErrorKind::InvalidArgument:
    case FileErrorKind::NameTooLong:
      return i18n::tr("preview.archive.damaged");
    default:
      return i18n::tr(kArchiveUnreadableKey);
    }
  }

  std::string archiveBadge(const FileError& error) {
    switch (error.kind) {
    case FileErrorKind::Unsupported:
    case FileErrorKind::Unavailable:
      if (needsSevenZip(error)) {
        return i18n::tr("preview.badge.needs-tool");
      }
      if (needsOther(error)) {
        return i18n::tr("preview.badge.unsupported");
      }
      if (beyondLimit(error)) {
        return i18n::tr("preview.badge.too-large");
      }
      return i18n::tr("preview.status.read-error");
    case FileErrorKind::Missing:
      return i18n::tr("preview.badge.missing-part");
    case FileErrorKind::Denied:
      return i18n::tr("preview.badge.no-access");
    case FileErrorKind::Changed:
      return i18n::tr("preview.status.file-changed");
    case FileErrorKind::InvalidArgument:
    case FileErrorKind::NameTooLong:
      return i18n::tr("preview.badge.damaged");
    default:
      return i18n::tr("preview.status.read-error");
    }
  }

  std::string textBadge(const TextDocument& document) {
    switch (document.state) {
    case TextDocumentState::Shown:
      return isEmptyText(document.facts) ? i18n::tr("preview.status.empty") : "";
    case TextDocumentState::Cut:
      return i18n::tr("preview.status.truncated");
    case TextDocumentState::NotText:
      return document.facts.bytes == 0 ? i18n::tr("preview.status.empty") : i18n::tr("preview.status.not-utf8");
    case TextDocumentState::PrivateKey:
      return i18n::tr("preview.badge.private-key");
    case TextDocumentState::Container:
      return i18n::tr("preview.badge.key-container");
    case TextDocumentState::Unreadable:
      return i18n::tr("preview.status.read-error");
    case TextDocumentState::NotInEncoding:
      return i18n::tr("preview.badge.wrong-encoding");
    case TextDocumentState::Changed:
      return i18n::tr("preview.status.file-changed");
    case TextDocumentState::Cancelled:
      break;
    }
    return "";
  }

  std::string tableBadge(const formats::TableGrid& table) {
    if (table.rowCount == 0 || table.columnCount == 0) {
      return i18n::tr("preview.status.empty");
    }
    return table.rowsCut || table.columnsCut || table.truncated ? i18n::tr("preview.status.truncated") : "";
  }

  std::string documentBadge(const formats::StyledDocument& document) {
    if (document.blocks.empty()) {
      return i18n::tr("preview.status.empty");
    }
    return document.truncated() ? i18n::tr("preview.status.truncated") : "";
  }

  std::string documentFailureBadge(DocumentFailure failure) {
    switch (failure) {
    case DocumentFailure::TooLarge:
      return i18n::tr("preview.badge.too-large");
    case DocumentFailure::Protected:
      return i18n::tr("preview.badge.password-needed");
    case DocumentFailure::Empty:
      return i18n::tr("preview.status.empty");
    case DocumentFailure::PrivateKey:
      return i18n::tr("preview.badge.private-key");
    case DocumentFailure::Cancelled:
      return "";
    case DocumentFailure::Unreadable:
    case DocumentFailure::NotLocal:
      break;
    }
    return i18n::tr("preview.status.read-error");
  }

  bool isProblemBadge(std::string_view badge) {
    constexpr auto kProblems = std::array{
        "preview.status.read-error",  "preview.badge.damaged",     "preview.badge.no-access",
        "preview.badge.missing-part", "preview.badge.cannot-play",
    };
    return std::ranges::any_of(kProblems, [&](const char* key) { return badge == i18n::tr(key); });
  }
} // namespace luciole
