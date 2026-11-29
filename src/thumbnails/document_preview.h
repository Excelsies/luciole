#pragma once

#include "formats/styled_text.h"
#include "fs/cancel_token.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace luciole {
  enum class DocumentFormat : std::uint8_t { Word, OpenDocument };

  // Documents larger than this are not previewed.
  inline constexpr std::uint64_t kMaxDocumentFileBytes = 64U * 1024U * 1024U;
  // The most the helper may answer with: a run costs at most 6 bytes beyond its text, a line 5 and a block 31.
  inline constexpr std::size_t kMaxDocumentResultBytes = 4U * 1024U * 1024U;
  static_assert(
      (formats::kStyledTextBytes * 7) + (formats::kStyledTextLines * (5 + 31)) + 16 <= kMaxDocumentResultBytes
  );

  // Why a document shows no text. The helper reports Unreadable, TooLarge and Protected; the others are found
  // before it starts.
  enum class DocumentFailure : std::uint8_t {
    Unreadable, // not a document, damaged, cut short, encrypted, or past a parser limit
    TooLarge,   // the file or a part of it is past a size limit
    Protected,  // a password-protected Word document, which is not a ZIP archive but an OLE compound file
    Empty,      // a file with no bytes
    PrivateKey, // the text holds private key material
    NotLocal,   // not a local file
    Cancelled,
  };

  // The sentence that says it, fit to show in place of the document.
  std::string_view documentFailureMessage(DocumentFailure failure);

  // The kind of document a file is, from its content type, then from its name: Word (.docx, .docm, .dotx, .dotm)
  // and OpenDocument text (.odt, .ott); none for other files, presentations and spreadsheets included.
  std::optional<DocumentFormat> documentFormat(std::string_view name, std::string_view contentType);

  // The helper's answer, big-endian: "NDR1", a flag byte (1: bytes cut, 2: lines cut, 4: a line cut at the column
  // limit, 8: cut at a parser limit), the block count, and each block as its kind byte (0 prose, 1 table), heading
  // level, list indent, column count, marker (a u32 length and bytes), line count and lines; a line is a flag byte (1:
  // continues), its run count and runs; a run is its role byte, a style byte (1: italic, 2: bold) and its text with
  // a u32 length. A failure is "NDE1" and one byte, the DocumentFailure.
  std::string encodeDocument(const formats::StyledDocument& document);
  std::string encodeDocumentFailure(DocumentFailure failure);
  // Reads an answer, checking every count, length, kind, role and text against what the readers produce before it is
  // used: at most kStyledTextLines blocks and lines and kStyledTextBytes of text, valid text without line breaks, and
  // table lines in whole rows. Anything malformed or with bytes left over is Unreadable; a failure the helper may
  // report is passed on.
  std::expected<formats::StyledDocument, DocumentFailure> decodeDocumentResult(std::string_view bytes);

  // Helper command line: the document is descriptor 3 and the answer goes to standard output.
  std::vector<std::string> documentPreviewArguments(DocumentFormat format);
  // Private helper protocol: "word" or "odf". Reads the archive parts with ZipMemberLimits and the text with
  // DocumentLimits, and answers in the format above.
  int runDocumentPreviewWorker(std::span<const std::string_view> arguments);

  // Blocking; run on a worker. Reads the text of the document at `path` in the resource-limited helper.
  std::expected<formats::StyledDocument, DocumentFailure>
  readDocumentPreview(const std::filesystem::path& path, DocumentFormat format, const CancelToken& token);
} // namespace luciole
