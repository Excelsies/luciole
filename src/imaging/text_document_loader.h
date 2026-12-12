#pragma once

#include "formats/file_kind.h"
#include "formats/styled_text.h"
#include "formats/text_facts.h"
#include "fs/cancel_token.h"
#include "fs/file_error.h"
#include "fs/location.h"
#include "fs/user_file_save.h"
#include "imaging/text_encoding.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A file's text read and styled off the main context, for a text preview.
namespace luciole {
  inline constexpr std::size_t kTextDocumentReadBytes = formats::kStyledTextBytes;

  enum class TextDocumentState : std::uint8_t {
    Shown,         // the whole text
    Cut,           // the first part of a file too large to show in full
    NotText,       // a hex dump of the first bytes
    PrivateKey,    // the bytes hold private key material; nothing is shown
    Container,     // a binary certificate or key container; nothing is shown, not even as hex
    Unreadable,    // message holds the reason
    NotInEncoding, // an encoding chosen for the bytes cannot read them; message is the sentence that says where
    Changed,       // the file changed while it was read
    Cancelled,
  };

  struct TextDocumentFacts {
    std::size_t bytes = 0; // bytes read
    std::size_t lines = 0; // lines of the text read; zero for NotText
    formats::TextFacts text{};
    bool cut = false; // the file holds more than the document shows
    // How the bytes were read: UTF-16 and UTF-32 text is converted to UTF-8 for the document.
    TextEncoding encoding = TextEncoding::Utf8;
    // The encoding the text was read as, by its converter name ("UTF-8", "WINDOWS-1252"); empty for bytes that are
    // not text.
    std::string charset = {}; // NOLINT(readability-redundant-member-init): designated initializers.
    // The encodings the bytes can be read as, most likely first (see charsetCandidates); empty for bytes that are not
    // text or whose file is not of a text kind.
    std::vector<std::string> charsets = {}; // NOLINT(readability-redundant-member-init)
  };

  // The file holds no text: no bytes, nothing after its byte order mark, or only a mark.
  inline bool isEmptyText(const TextDocumentFacts& facts) {
    return facts.bytes == 0
        || (facts.encoding != TextEncoding::Utf8 && facts.lines == 0)
        || (facts.text.byteOrderMark && facts.bytes <= 3);
  }

  // How a text is laid out: Rendered is the Workbench's read-only page (Markdown as blocks, JSON printed, prose
  // wrapping); Source shows line N of the file as line N, colored as source, for the side pane and the editor.
  enum class TextPresentation : std::uint8_t { Rendered, Source };

  struct TextRequest {
    // Defaults so that a caller names only what it has (designated initializers).
    std::string_view name = {};        // NOLINT(readability-redundant-member-init)
    std::string_view contentType = {}; // NOLINT(readability-redundant-member-init)
    std::string_view charset = {};     // NOLINT(readability-redundant-member-init); empty: the first the bytes suggest
    TextPresentation presentation = TextPresentation::Rendered;
    formats::StyledTextLimits limits{};
  };

  struct TextDocument {
    TextDocumentState state = TextDocumentState::Cancelled;
    std::shared_ptr<const formats::StyledDocument> document; // Shown, Cut and NotText
    formats::FileKind kind{};
    TextDocumentFacts facts{};
    std::optional<UserFileIdentity> identity; // the revision read, with the document
    std::string message;                      // Unreadable: the system's reason
    // The kind came from the bytes or a generic text type, not from the name or a listed type: the external
    // highlighter may color it. Only a Shown or Cut document has it.
    bool unknownLanguage = false;
    // The cleaned text the document was styled from (styledShownText); kept only when unknownLanguage is set.
    std::shared_ptr<const std::string> shownText;
  };

  // Blocking; run on a worker. The text is read as `charset`, a converter name, or as the first of the encodings its
  // bytes can be read as (charsetCandidates): UTF-8 or the Unicode forms with a byte order mark or unambiguous
  // without one, or else, for a file of a text kind or a type that allows text, the legacy encoding the detector and
  // the listed order put first. The facts name the encoding and list the others. A `charset` the bytes cannot be read
  // as gives Unreadable with a sentence saying where they stop being it; the facts still list the candidates.
  // Bytes no encoding reads are NotText with a hex dump. The kind comes from the name, then from the content type,
  // then from the bytes (text with no control characters beyond tabs, line breaks, form feeds and escapes is plain
  // text). Private key material is refused before anything else, in the converted text too. A file of a non-text
  // kind, or text holding a NUL byte, is NotText with a hex dump. A read cut at its limit drops an incomplete last
  // character or a lone final CR before the facts are taken. Text is Cut when the read or the document stops short
  // of the file.
  TextDocument textDocument(std::expected<UserFileContent, FileError> read, const TextRequest& request);

  // Reads at most kTextDocumentReadBytes on a worker and builds the document on another; done runs on the calling
  // thread's main context, also after cancellation.
  void startTextDocumentLoad(
      Location location, const TextRequest& request, const CancelToken& token,
      std::move_only_function<void(TextDocument)> done
  );
} // namespace luciole
