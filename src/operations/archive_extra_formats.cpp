#include "operations/archive_extra_formats.h"

#include "fs/archive_extra_types.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <archive.h>
#include <archive_entry.h>
#include <array>
#include <charconv>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>
#include <zlib.h>

namespace {
  using namespace luciole;
  using namespace luciole::archive_work;
  // Members that index an ar archive: GNU's 64-bit symbol table and the BSD ones. libarchive consumes GNU's "/" and
  // "//" itself.
  constexpr std::array<std::string_view, 5> kIndexMembers{
      "/SYM64/", "__.SYMDEF", "__.SYMDEF SORTED", "__.SYMDEF_64", "__.SYMDEF_64 SORTED"
  };
  bool isArchiveIndex(struct archive* reader, struct archive_entry* entry) {
    if ((archive_format(reader) & ARCHIVE_FORMAT_BASE_MASK) != ARCHIVE_FORMAT_AR) {
      return false;
    }
    const char* name = archive_entry_pathname(entry);
    return name && std::ranges::find(kIndexMembers, std::string_view(name)) != kIndexMembers.end();
  }

  constexpr std::string_view kArMagic = "!<arch>\n";
  constexpr std::size_t kArHeaderBytes = 60;
  constexpr std::size_t kArSizeAt = 48, kArSizeWidth = 10;

  // Whether the file itself, before any decompression, starts as an ar archive.
  bool startsAsAr(Input& input) {
    std::array<char, kArMagic.size()> head{};
    const auto count = input.read(head);
    input.seek(0, SEEK_SET);
    return count == head.size() && std::string_view(head.data(), count) == kArMagic;
  }

  // Every member whose name starts with "//" may be the GNU long-name table, the one member libarchive reads whole
  // with no limit of its own. A BSD "#1/N" name is capped by libarchive at about 1 MiB, and it refuses a second table.
  bool maybeNameTable(std::string_view header) { return header.starts_with("//"); }

  [[noreturn]] void malformedHeader() {
    throwFileError(
        FileErrorKind::InvalidArgument,
        i18n::tr("operations.archive-extra-formats.ar-archive-has-malformed-member-header")
    );
  }

  // The size field as ar writes it: decimal digits, then spaces. libarchive also accepts leading spaces, NUL and
  // trailing letters; the walk refuses all of them so that it never reads the file differently from libarchive.
  std::uint64_t memberSize(std::string_view header) {
    auto field = header.substr(kArSizeAt, kArSizeWidth);
    const auto digits = field.substr(0, field.find(' '));
    std::uint64_t size = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), size);
    if (digits.empty()
        || parsed.ec != std::errc{}
        || parsed.ptr != digits.data() + digits.size()
        || field.substr(digits.size()).find_first_not_of(' ') != std::string_view::npos) {
      malformedHeader();
    }
    return size;
  }

  // Walks the member headers of a plain ar file and refuses a name table that libarchive would hold beyond the
  // metadata limit. A complete header that is not well formed is refused: a walk that merely stopped there could
  // miss a table that libarchive still finds.
  void requireBoundedTables(Input& input, const Work& work) {
    const auto fileSize = static_cast<std::uint64_t>(input.seek(0, SEEK_END));
    std::uint64_t position = kArMagic.size();
    // Twice the entry limit, saturating: index members do not count as entries. The file size bounds the walk anyway.
    const auto entries = work.limits.maxEntries;
    const std::size_t bound = entries > (std::numeric_limits<std::size_t>::max() - 2) / 2
        ? std::numeric_limits<std::size_t>::max()
        : 2 * entries + 2;
    const std::uint64_t tableLimit = work.limits.maxMetadataBytes;
    std::size_t seen = 0;
    for (; seen < bound && position + kArHeaderBytes <= fileSize; ++seen) {
      work.check();
      std::array<char, kArHeaderBytes> header{};
      input.seek(static_cast<std::int64_t>(position), SEEK_SET);
      if (input.read(header) != header.size()) {
        malformedHeader();
      }
      const std::string_view view(header.data(), header.size());
      if (view.substr(kArHeaderBytes - 2) != "`\n") {
        malformedHeader();
      }
      const auto size = memberSize(view);
      if (maybeNameTable(view) && size > tableLimit) {
        throwFileError(
            FileErrorKind::Unsupported, i18n::tr("operations.archive-extra-formats.ar-long-name-table-too-large")
        );
      }
      position += kArHeaderBytes + size + (size % 2);
    }
    input.seek(0, SEEK_SET);
    if (seen == bound) {
      throwFileError(FileErrorKind::Unsupported, i18n::tr("operations.archive-support.archive-has-too-many-entries"));
    }
  }

  // zlib's gzip framing: a 10-byte member header at the least.
  constexpr std::size_t kGzipHeaderBytes = 10;
  constexpr int kGzipWindowBits = 15 + 16;
  constexpr std::size_t kGzipChunk = 64U * 1024U;

  struct Inflater {
    z_stream stream{};
    Inflater() {
      const auto status = inflateInit2(&stream, kGzipWindowBits);
      if (status == Z_MEM_ERROR) {
        throwFileError(
            FileErrorKind::Other,
            i18n::tr("operations.archive-extra-formats.could-not-allocate-memory-for-gzip-decoder")
        );
      }
      if (status != Z_OK) {
        throwFileError(FileErrorKind::Other, i18n::tr("operations.archive-extra-formats.could-not-start-gzip-decoder"));
      }
    }
    ~Inflater() { inflateEnd(&stream); }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
  };

  // A failure in the header of a member after the first is data past the end; anywhere else the stream is damaged.
  [[noreturn]] void gzipFailed(std::size_t members, const z_stream& stream, bool truncated) {
    if (members > 0 && stream.total_in < kGzipHeaderBytes) {
      throwFileError(
          FileErrorKind::InvalidArgument, i18n::tr("operations.archive-extra-formats.gzip-file-has-data-after-its-end")
      );
    }
    throwFileError(
        FileErrorKind::InvalidArgument,
        truncated ? i18n::tr("operations.archive-extra-formats.gzip-file-is-truncated")
                  : i18n::tr(
                        "operations.archive-extra-formats.the-gzip-file-is-corrupt-reason", "reason",
                        stream.msg ? stream.msg : "inflate failed"
                    )
    );
  }
} // namespace

void luciole::archive_work::requireGzipTrailers(struct archive* reader, const Location& source, Work& work) {
  // Filter 0 is applied last, next to the archive format; the file's own layer has the highest index but the
  // final none entry, the file source.
  const int count = archive_filter_count(reader);
  int own = -1;
  for (int i = 0; i < count; ++i) {
    if (archive_filter_code(reader, i) != ARCHIVE_FILTER_NONE) {
      own = i;
    }
  }
  bool gzip = false;
  for (int i = 0; i < count; ++i) {
    if (archive_filter_code(reader, i) != ARCHIVE_FILTER_GZIP) {
      continue;
    }
    if (i != own) {
      throwFileError(
          FileErrorKind::Unsupported,
          i18n::tr("operations.archive-extra-formats.gzip-stream-inside-another-compression-cannot-be")
      );
    }
    gzip = true;
  }
  if (!gzip) {
    return;
  }
  const auto budget = decodedContainerBudget(work.limits);
  Input input(source, work);
  Inflater inflater;
  auto& stream = inflater.stream;
  std::vector<char> in(kGzipChunk), out(kGzipChunk);
  std::uint64_t total = 0;
  std::size_t members = 0;
  bool open = false, padded = false;
  // Each pass takes input or yields output, so the loops end with the file and the bytes it inflates to.
  for (;;) {
    work.check();
    const auto count = input.read(in);
    if (count == 0) {
      break;
    }
    stream.next_in = reinterpret_cast<Bytef*>(in.data());
    stream.avail_in = static_cast<uInt>(count);
    while (stream.avail_in > 0) {
      work.check();
      // After a member only NUL padding may follow, up to the end of the file; a member after padding would be
      // dropped by every other reader, so it is refused with the rest.
      if (members > 0 && !open) {
        if (*stream.next_in == 0) {
          padded = true;
          ++stream.next_in;
          --stream.avail_in;
          continue;
        }
        if (padded) {
          gzipFailed(members, stream, false);
        }
      }
      stream.next_out = reinterpret_cast<Bytef*>(out.data());
      stream.avail_out = static_cast<uInt>(out.size());
      const auto before = stream.avail_in;
      const auto status = inflate(&stream, Z_NO_FLUSH);
      const auto produced = out.size() - stream.avail_out;
      if (produced > budget - total) {
        throwFileError(
            FileErrorKind::Unsupported,
            i18n::tr("operations.archive-reader.compressed-archive-exceeds-its-decoded-container")
        );
      }
      total += produced;
      if (status == Z_MEM_ERROR) {
        throwFileError(
            FileErrorKind::Other,
            i18n::tr("operations.archive-extra-formats.could-not-allocate-memory-for-gzip-decoder")
        );
      }
      if ((status != Z_OK && status != Z_STREAM_END) || (stream.avail_in == before && produced == 0)) {
        gzipFailed(members, stream, false);
      }
      open = true;
      if (status == Z_STREAM_END) {
        ++members;
        open = false;
        if (inflateReset(&stream) != Z_OK) {
          throwFileError(
              FileErrorKind::Other, i18n::tr("operations.archive-extra-formats.could-not-continue-gzip-decoder")
          );
        }
      }
    }
  }
  if (open) {
    gzipFailed(members, stream, true);
  }
}

void luciole::archive_work::enableExtraFilters(struct archive* reader, Work& work) {
  if (archiveExtraNeedAvailable(ArchiveExtraNeed::Lz4)) {
    requireArchive(archive_read_support_filter_lz4(reader), reader, work);
  }
  if (archiveExtraNeedAvailable(ArchiveExtraNeed::Compress)) {
    requireArchive(archive_read_support_filter_compress(reader), reader, work);
  }
}

void luciole::archive_work::enableExtraFormats(struct archive* reader, Input& input, Work& work) {
  // Only a file that is itself an ar archive: libarchive would also find one behind a decompression filter.
  if (startsAsAr(input)) {
    requireBoundedTables(input, work);
    requireArchive(archive_read_support_format_ar(reader), reader, work);
  }
  requireArchive(archive_read_support_format_cpio(reader), reader, work);
}

bool luciole::archive_work::extraFilterNeedsRawPass(int filterCode) {
  return filterCode == ARCHIVE_FILTER_LZ4 || filterCode == ARCHIVE_FILTER_COMPRESS;
}

int luciole::archive_work::nextHeader(struct archive* reader, struct archive_entry** entry, const Work& work) {
  for (std::size_t skipped = 0;; ++skipped) {
    const auto status = archive_read_next_header(reader, entry);
    if (status != ARCHIVE_OK || !isArchiveIndex(reader, *entry)) {
      return status;
    }
    work.check();
    if (skipped >= work.limits.maxEntries) {
      throwFileError(FileErrorKind::Unsupported, i18n::tr("operations.archive-support.archive-has-too-many-entries"));
    }
  }
}

void luciole::archive_work::requireArchiveEnd(struct archive* reader, Input& input) {
  if ((archive_format(reader) & ARCHIVE_FORMAT_BASE_MASK) != ARCHIVE_FORMAT_AR) {
    return;
  }
  if (archive_filter_bytes(reader, -1) != input.seek(0, SEEK_END)) {
    throwFileError(
        FileErrorKind::InvalidArgument,
        i18n::tr("operations.archive-extra-formats.ar-archive-has-truncated-trailing-header")
    );
  }
}

void luciole::archive_work::requireHardlinkData(
    struct archive* reader, struct archive_entry* header, const std::string& target,
    const std::vector<ArchiveEntry>& entries, const std::map<std::string, std::size_t>& known
) {
  if ((archive_format(reader) & ARCHIVE_FORMAT_BASE_MASK) != ARCHIVE_FORMAT_CPIO) {
    return;
  }
  const auto size = archive_entry_size_is_set(header) ? archive_entry_size(header) : 0;
  if (size <= 0) {
    return;
  }
  const auto found = known.find(target);
  const bool same = found != known.end()
      && entries[found->second].kind == ArchiveEntryKind::File
      && entries[found->second].size == static_cast<std::uint64_t>(size);
  if (!same) {
    throwFileError(
        FileErrorKind::Unsupported, i18n::tr("operations.archive-extra-formats.archive-hard-link-carries-data-that-its")
    );
  }
}
