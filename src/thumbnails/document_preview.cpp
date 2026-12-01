#include "thumbnails/document_preview.h"

#include "formats/document_odf.h"
#include "formats/document_text.h"
#include "formats/document_word.h"
#include "formats/styled_markdown.h"
#include "fs/gio_interop.h"
#include "fs/posix_fd.h"
#include "i18n/i18n.h"
#include "thumbnails/provider_process.h"
#include "thumbnails/zip_members.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace {
  using luciole::DocumentFailure;
  using luciole::formats::BlockKind;
  using luciole::formats::StyledBlock;
  using luciole::formats::StyledDocument;
  using luciole::formats::StyleRole;

  constexpr std::string_view kResultMagic = "NDR1";
  constexpr std::string_view kFailureMagic = "NDE1";
  // The first bytes of an OLE compound file, which holds a password-protected Word document.
  constexpr std::array<unsigned char, 8> kCompoundFile{0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
  // The directory name of the stream that holds an encrypted package, in UTF-16LE.
  constexpr std::string_view kEncryptedPackage{
      "E\0n\0c\0r\0y\0p\0t\0e\0d\0P\0a\0c\0k\0a\0g\0e\0", 32 // check-i18n:ignore-line
  };
  // Bits of the answer's flag byte.
  constexpr std::uint8_t kBytesCapped = 1;
  constexpr std::uint8_t kLinesCapped = 2;
  constexpr std::uint8_t kWidthCapped = 4;
  constexpr std::uint8_t kParserCapped = 8;
  constexpr std::uint8_t kAllFlags = kBytesCapped | kLinesCapped | kWidthCapped | kParserCapped;
  constexpr std::uint8_t kProseBlock = 0;
  constexpr std::uint8_t kTableBlock = 1;
  constexpr std::uint8_t kItalicBit = 1;
  constexpr std::uint8_t kBoldBit = 2;
  constexpr std::uint8_t kMaxHeading = 6;
  constexpr std::size_t kFailureKinds = 3; // Unreadable, TooLarge and Protected come from the helper

  // Archive parts kept in memory: the text, the styles and the numbering of one document.
  constexpr luciole::ZipMemberLimits kZipLimits{
      .maxMemberBytes = 32U * 1024U * 1024U, .maxTotalBytes = 64U * 1024U * 1024U, .maxMembers = 10'000
  };

  std::unexpected<DocumentFailure> failure(DocumentFailure why) { return std::unexpected(why); }

  void putU32(std::string& out, std::size_t value) {
    const auto field = static_cast<std::uint32_t>(value);
    for (unsigned shift = 32; shift > 0; shift -= 8) {
      out += static_cast<char>((field >> (shift - 8)) & 0xFFU);
    }
  }

  void putText(std::string& out, std::string_view text) {
    putU32(out, text.size());
    out += text;
  }

  bool isRole(std::uint8_t role) {
    return role == static_cast<std::uint8_t>(StyleRole::Plain)
        || role == static_cast<std::uint8_t>(StyleRole::Heading)
        || role == static_cast<std::uint8_t>(StyleRole::Emphasis)
        || role == static_cast<std::uint8_t>(StyleRole::Strong)
        || role == static_cast<std::uint8_t>(StyleRole::Link);
  }

  // Text as the readers make it: well-formed, with no control character but tab, and on one line.
  bool isCleanText(std::string_view text) {
    return text.find_first_of("\r\n") == std::string_view::npos && luciole::formats::styled::cleanedText(text) == text;
  }

  // Reads big-endian fields; every read checks the bytes left first.
  class AnswerReader {
  public:
    explicit AnswerReader(std::string_view bytes) : m_rest(bytes) {}

    bool empty() const noexcept { return m_rest.empty(); }

    std::optional<std::uint32_t> u32() {
      if (m_rest.size() < 4) {
        return std::nullopt;
      }
      std::uint32_t value = 0;
      for (std::size_t i = 0; i < 4; ++i) {
        value = (value << 8U) | static_cast<unsigned char>(m_rest[i]);
      }
      m_rest.remove_prefix(4);
      return value;
    }

    std::optional<std::uint8_t> u8() {
      if (m_rest.empty()) {
        return std::nullopt;
      }
      const auto value = static_cast<std::uint8_t>(m_rest.front());
      m_rest.remove_prefix(1);
      return value;
    }

    // A u32 length of at most `maxBytes`, then that many bytes.
    std::optional<std::string_view> text(std::size_t maxBytes) {
      const auto size = u32();
      if (!size || *size > maxBytes || *size > m_rest.size()) {
        return std::nullopt;
      }
      const std::string_view value = m_rest.substr(0, *size);
      m_rest.remove_prefix(*size);
      return value;
    }

  private:
    std::string_view m_rest;
  };

  // What the answer may still hold: lines of all blocks together and bytes of text.
  struct Budget {
    std::size_t lines = luciole::formats::kStyledTextLines;
    std::size_t bytes = luciole::formats::kStyledTextBytes;
  };

  std::optional<luciole::formats::StyledLine> readLine(AnswerReader& reader, Budget& budget) {
    const auto flags = reader.u8();
    const auto runs = reader.u32();
    // Every run holds at least one byte, so the bytes left bound the runs.
    if (!flags || *flags > 1 || !runs || *runs > budget.bytes) {
      return std::nullopt;
    }
    luciole::formats::StyledLine line;
    line.continues = *flags == 1;
    for (std::uint32_t i = 0; i < *runs; ++i) {
      const auto role = reader.u8();
      const auto style = reader.u8();
      const auto text = reader.text(budget.bytes);
      if (!role
          || !style
          || !text
          || !isRole(*role)
          || *style > (kItalicBit | kBoldBit)
          || text->empty()
          || !isCleanText(*text)) {
        return std::nullopt;
      }
      budget.bytes -= text->size();
      line.runs.push_back({
          .text = std::string(*text),
          .role = static_cast<StyleRole>(*role),
          .italic = (*style & kItalicBit) != 0,
          .bold = (*style & kBoldBit) != 0,
      });
    }
    return line;
  }

  std::optional<StyledBlock> readBlock(AnswerReader& reader, Budget& budget) {
    const auto kind = reader.u8();
    const auto heading = reader.u8();
    const auto indent = reader.u8();
    const auto columns = reader.u32();
    const auto marker = reader.text(luciole::formats::kMaxDocumentMarkerBytes);
    const auto lines = reader.u32();
    if (!kind || !heading || !indent || !columns || !marker || !lines) {
      return std::nullopt;
    }
    const bool table = *kind == kTableBlock;
    const bool valid = (*kind == kProseBlock || table)
        && *heading <= kMaxHeading
        && *indent <= luciole::formats::kMaxDocumentIndent
        && isCleanText(*marker)
        && *lines >= 1
        && *lines <= budget.lines
        && (table ? (*columns >= 1
                     && *columns <= luciole::formats::kMaxDocumentColumns
                     && *lines % *columns == 0
                     && *heading == 0
                     && *indent == 0
                     && marker->empty())
                  : *columns == 0);
    if (!valid) {
      return std::nullopt;
    }
    StyledBlock block;
    block.kind = table ? BlockKind::Table : BlockKind::Prose;
    block.heading = *heading;
    block.indent = *indent;
    block.marker = std::string(*marker);
    if (table) {
      block.columns = *columns;
      block.alignments.assign(*columns, luciole::formats::CellAlign::Start);
    }
    budget.lines -= *lines;
    for (std::uint32_t i = 0; i < *lines; ++i) {
      auto line = readLine(reader, budget);
      if (!line) {
        return std::nullopt;
      }
      block.lines.push_back(std::move(*line));
    }
    return block;
  }

  bool writeAll(int fd, std::string_view bytes) {
    std::size_t offset = 0;
    // Each pass writes at least one byte or is an interruption; interruptions are bounded too.
    for (std::size_t pass = 0; offset < bytes.size() && pass <= bytes.size() + 64; ++pass) {
      const auto count = ::write(fd, bytes.data() + offset, bytes.size() - offset);
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count <= 0) {
        return false;
      }
      offset += static_cast<std::size_t>(count);
    }
    return offset == bytes.size();
  }

  std::optional<std::string> readAll(int fd, std::size_t size) {
    std::string bytes(size, '\0');
    std::size_t offset = 0;
    for (std::size_t pass = 0; offset < size && pass <= size + 64; ++pass) {
      const auto count = ::pread(fd, bytes.data() + offset, size - offset, static_cast<off_t>(offset));
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count <= 0) {
        return std::nullopt;
      }
      offset += static_cast<std::size_t>(count);
    }
    return offset == size ? std::optional(std::move(bytes)) : std::nullopt;
  }

  bool isCompoundFile(int fd) {
    std::array<unsigned char, kCompoundFile.size()> head{};
    const auto count = ::pread(fd, head.data(), head.size(), 0);
    return count == static_cast<ssize_t>(head.size()) && head == kCompoundFile;
  }

  // Whether the compound file's directory names an EncryptedPackage stream, which is what a Word document with a
  // password holds. The name is searched for as UTF-16LE in the whole file, which is at most kMaxDocumentFileBytes,
  // in windows of kScanBytes that overlap by the name's length less one: one window per pass, so at most about 65
  // passes. A window is read in full, an interrupted read tried again and a short one continued; a read that fails
  // or finds the file shorter than it was says no, and the read passes of a window are bounded as `readAll`'s are.
  bool holdsEncryptedPackage(int fd, std::size_t size) {
    constexpr std::size_t kScanBytes = 1024U * 1024U;
    const std::string_view name = kEncryptedPackage;
    std::string buffer(kScanBytes, '\0');
    for (std::size_t offset = 0; offset < size; offset += kScanBytes - (name.size() - 1)) {
      const std::size_t want = std::min(kScanBytes, size - offset);
      std::size_t have = 0;
      // Each pass reads at least one byte or is an interruption; interruptions are bounded too.
      for (std::size_t pass = 0; have < want && pass <= want + 64; ++pass) {
        const auto count = ::pread(fd, buffer.data() + have, want - have, static_cast<off_t>(offset + have));
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          break;
        }
        have += static_cast<std::size_t>(count);
      }
      if (have < want) {
        return false;
      }
      if (std::string_view(buffer.data(), have).contains(name)) {
        return true;
      }
      if (want < kScanBytes) {
        return false;
      }
    }
    return false;
  }

  // The answer for descriptor 3: the document's text, or a failure. Each part the reader asks for is read in a pass
  // of its own, so parts it never asks for count toward no limit; the total limit spans the passes.
  std::string documentAnswer(luciole::DocumentFormat format) {
    using luciole::ZipMemberError;
    // A compound file is no ZIP archive: with an encrypted package it is a document with a password, and any other
    // is not a document that can be read.
    if (format == luciole::DocumentFormat::Word && isCompoundFile(3)) {
      struct stat info{};
      const bool encrypted = ::fstat(3, &info) == 0 && holdsEncryptedPackage(3, static_cast<std::size_t>(info.st_size));
      return luciole::encodeDocumentFailure(encrypted ? DocumentFailure::Protected : DocumentFailure::Unreadable);
    }
    std::size_t kept = 0;
    std::optional<ZipMemberError> failed;
    const luciole::formats::MemberReader reader = [&](std::string_view name) -> std::optional<std::string> {
      if (failed) {
        return std::nullopt;
      }
      luciole::ZipMemberLimits limits = kZipLimits;
      limits.maxTotalBytes = kZipLimits.maxTotalBytes - kept;
      const auto members =
          luciole::readZipMembers(3, [name](std::string_view member) { return member == name; }, limits);
      if (!members) {
        failed = members.error();
        return std::nullopt;
      }
      const std::string* bytes = members->find(name);
      if (bytes == nullptr) {
        return std::nullopt;
      }
      kept += bytes->size();
      return *bytes;
    };
    const auto document = format == luciole::DocumentFormat::OpenDocument ? luciole::formats::readOdt(reader)
                                                                          : luciole::formats::readWord(reader);
    if (failed) {
      const bool damaged = failed == ZipMemberError::Unreadable || failed == ZipMemberError::DuplicateName;
      return luciole::encodeDocumentFailure(damaged ? DocumentFailure::Unreadable : DocumentFailure::TooLarge);
    }
    if (!document) {
      return luciole::encodeDocumentFailure(DocumentFailure::Unreadable);
    }
    return luciole::encodeDocument(*document);
  }

  bool hasSuffix(std::string_view name, std::string_view suffix) {
    return name.size() > suffix.size()
        && std::ranges::equal(name.substr(name.size() - suffix.size()), suffix, {}, [](char c) {
             return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
           });
  }

  struct TypeFormat {
    std::string_view contentType;
    luciole::DocumentFormat format;
  };

  constexpr std::array kContentTypes{
      TypeFormat{
          "application/vnd.openxmlformats-officedocument.wordprocessingml.document", luciole::DocumentFormat::Word
      },
      TypeFormat{
          "application/vnd.openxmlformats-officedocument.wordprocessingml.template", luciole::DocumentFormat::Word
      },
      TypeFormat{"application/vnd.ms-word.document.macroEnabled.12", luciole::DocumentFormat::Word},
      TypeFormat{"application/vnd.ms-word.template.macroEnabled.12", luciole::DocumentFormat::Word},
      TypeFormat{"application/vnd.oasis.opendocument.text", luciole::DocumentFormat::OpenDocument},
      TypeFormat{"application/vnd.oasis.opendocument.text-template", luciole::DocumentFormat::OpenDocument},
  };

  constexpr std::array<std::pair<std::string_view, luciole::DocumentFormat>, 6> kSuffixes{{
      {".docx", luciole::DocumentFormat::Word},
      {".docm", luciole::DocumentFormat::Word},
      {".dotx", luciole::DocumentFormat::Word},
      {".dotm", luciole::DocumentFormat::Word},
      {".odt", luciole::DocumentFormat::OpenDocument},
      {".ott", luciole::DocumentFormat::OpenDocument},
  }};
} // namespace

std::string luciole::documentFailureMessage(DocumentFailure failure) {
  switch (failure) {
  case DocumentFailure::Unreadable:
    break;
  case DocumentFailure::TooLarge:
    return i18n::tr("thumbnails.document-preview.this-document-is-too-large-to-preview");
  case DocumentFailure::Protected:
    return i18n::tr("thumbnails.document-preview.this-document-is-password-protected-so-its");
  case DocumentFailure::Empty:
    return i18n::tr("thumbnails.document-preview.this-document-file-is-empty");
  case DocumentFailure::PrivateKey:
    return i18n::tr("thumbnails.document-preview.this-file-holds-private-key-so-it");
  case DocumentFailure::NotLocal:
    return i18n::tr("thumbnails.document-preview.only-local-files-are-shown-as-documents");
  case DocumentFailure::Cancelled:
    return i18n::tr("thumbnails.document-preview.reading-was-cancelled");
  }
  return i18n::tr("thumbnails.document-preview.this-document-could-not-be-read");
}

std::optional<luciole::DocumentFormat> luciole::documentFormat(std::string_view name, std::string_view contentType) {
  const auto* const known = std::ranges::find(kContentTypes, contentType, &TypeFormat::contentType);
  if (known != kContentTypes.end()) {
    return known->format;
  }
  for (const auto& [suffix, format] : kSuffixes) {
    if (hasSuffix(name, suffix)) {
      return format;
    }
  }
  return std::nullopt;
}

std::string luciole::encodeDocument(const formats::StyledDocument& document) {
  std::string out(kResultMagic);
  out += static_cast<char>(
      (document.bytesCapped ? kBytesCapped : 0)
      | (document.linesCapped ? kLinesCapped : 0)
      | (document.widthCapped ? kWidthCapped : 0)
      | (document.parserCapped ? kParserCapped : 0)
  );
  putU32(out, document.blocks.size());
  for (const auto& block : document.blocks) {
    if (block.kind != BlockKind::Prose && block.kind != BlockKind::Table) {
      throw std::logic_error("a document holds only prose and tables");
    }
    out += static_cast<char>(block.kind == BlockKind::Table ? kTableBlock : kProseBlock);
    out += static_cast<char>(block.heading);
    out += static_cast<char>(block.indent);
    putU32(out, block.kind == BlockKind::Table ? block.columns : 0);
    putText(out, block.marker);
    putU32(out, block.lines.size());
    for (const auto& line : block.lines) {
      out += static_cast<char>(line.continues ? 1 : 0);
      putU32(out, line.runs.size());
      for (const auto& run : line.runs) {
        out += static_cast<char>(run.role);
        out += static_cast<char>((run.italic ? kItalicBit : 0) | (run.bold ? kBoldBit : 0));
        putText(out, run.text);
      }
    }
  }
  return out;
}

std::string luciole::encodeDocumentFailure(DocumentFailure failure) {
  std::string out(kFailureMagic);
  out += static_cast<char>(failure);
  return out;
}

std::expected<luciole::formats::StyledDocument, luciole::DocumentFailure>
luciole::decodeDocumentResult(std::string_view bytes) {
  AnswerReader reader(bytes.substr(std::min<std::size_t>(bytes.size(), 4)));
  if (bytes.starts_with(kFailureMagic)) {
    const auto kind = reader.u8();
    if (kind && *kind < kFailureKinds && reader.empty()) {
      return failure(static_cast<DocumentFailure>(*kind));
    }
    return failure(DocumentFailure::Unreadable);
  }
  if (!bytes.starts_with(kResultMagic)) {
    return failure(DocumentFailure::Unreadable);
  }
  const auto flags = reader.u8();
  const auto blocks = reader.u32();
  if (!flags || (*flags & ~kAllFlags) != 0 || !blocks || *blocks > formats::kStyledTextLines) {
    return failure(DocumentFailure::Unreadable);
  }
  StyledDocument document;
  document.bytesCapped = (*flags & kBytesCapped) != 0;
  document.linesCapped = (*flags & kLinesCapped) != 0;
  document.widthCapped = (*flags & kWidthCapped) != 0;
  document.parserCapped = (*flags & kParserCapped) != 0;
  Budget budget;
  for (std::uint32_t i = 0; i < *blocks; ++i) {
    auto block = readBlock(reader, budget);
    if (!block) {
      return failure(DocumentFailure::Unreadable);
    }
    document.blocks.push_back(std::move(*block));
  }
  if (!reader.empty()) {
    return failure(DocumentFailure::Unreadable);
  }
  return document;
}

std::vector<std::string> luciole::documentPreviewArguments(DocumentFormat format) {
  return {"/proc/self/exe", "--document-preview-worker", format == DocumentFormat::OpenDocument ? "odf" : "word"};
}

int luciole::runDocumentPreviewWorker(std::span<const std::string_view> arguments) {
  if (arguments.size() != 1 || (arguments[0] != "word" && arguments[0] != "odf")) {
    return 2;
  }
  struct stat info{};
  if (::fstat(3, &info) < 0 || !S_ISREG(info.st_mode) || std::cmp_greater(info.st_size, kMaxDocumentFileBytes)) {
    return 2;
  }
  try {
    const auto format = arguments[0] == "odf" ? DocumentFormat::OpenDocument : DocumentFormat::Word;
    return writeAll(STDOUT_FILENO, documentAnswer(format)) ? 0 : 1;
  } catch (const std::exception&) {
    return 1;
  }
}

std::expected<luciole::formats::StyledDocument, luciole::DocumentFailure>
luciole::readDocumentPreview(const std::filesystem::path& path, DocumentFormat format, const CancelToken& token) {
  if (token.cancelled()) {
    return failure(DocumentFailure::Cancelled);
  }
  const Fd input(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
  struct stat info{};
  if (!input.valid() || ::fstat(input.get(), &info) < 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
    return failure(DocumentFailure::Unreadable);
  }
  if (info.st_size == 0) {
    return failure(DocumentFailure::Empty);
  }
  if (std::cmp_greater(info.st_size, kMaxDocumentFileBytes)) {
    return failure(DocumentFailure::TooLarge);
  }
  const Fd output(::memfd_create("luciole-document", MFD_CLOEXEC));
  if (!output.valid()) {
    return failure(DocumentFailure::Unreadable);
  }
  const auto ran = runProviderProcess(
      documentPreviewArguments(format), input.get(), gioCancellable(token), kMaxDocumentResultBytes, 1, output.get()
  );
  if (token.cancelled()) {
    return failure(DocumentFailure::Cancelled);
  }
  struct stat answer{};
  if (!ran || ::fstat(output.get(), &answer) < 0) {
    return failure(DocumentFailure::Unreadable);
  }
  if (answer.st_size <= 0 || std::cmp_greater(answer.st_size, kMaxDocumentResultBytes)) {
    return failure(DocumentFailure::Unreadable);
  }
  const auto bytes = readAll(output.get(), static_cast<std::size_t>(answer.st_size));
  if (!bytes) {
    return failure(DocumentFailure::Unreadable);
  }
  return decodeDocumentResult(*bytes);
}
