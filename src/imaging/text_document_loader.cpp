#include "imaging/text_document_loader.h"

#include "editing/source_document.h"
#include "formats/hex_dump.h"
#include "fs/background_job.h"
#include "fs/file_metadata.h"
#include "imaging/text_charset.h"
#include "model/private_key.h"

#include <algorithm>
#include <array>
#include <utility>

namespace luciole {
  namespace {
    struct TypeName {
      std::string_view type;
      std::string_view name; // a file name that fileKind reads as the type's kind
    };

    constexpr std::array kTypeNames{
        TypeName{"application/json", "a.json"},
        TypeName{"application/xml", "a.xml"},
        TypeName{"text/xml", "a.xml"},
        TypeName{"text/html", "a.html"},
        TypeName{"text/css", "a.css"},
        TypeName{"text/markdown", "a.md"},
        TypeName{"text/x-markdown", "a.md"},
        TypeName{"application/yaml", "a.yaml"},
        TypeName{"application/x-yaml", "a.yaml"},
        TypeName{"text/yaml", "a.yaml"},
        TypeName{"text/x-yaml", "a.yaml"},
        TypeName{"application/toml", "a.toml"},
        TypeName{"text/x-toml", "a.toml"},
        TypeName{"text/x-python", "a.py"},
        TypeName{"text/x-python3", "a.py"},
        TypeName{"application/x-shellscript", "a.sh"},
        TypeName{"text/x-shellscript", "a.sh"},
        TypeName{"text/x-csrc", "a.c"},
        TypeName{"text/x-chdr", "a.c"},
        TypeName{"text/x-c++src", "a.cpp"},
        TypeName{"text/x-c++hdr", "a.cpp"},
        TypeName{"text/rust", "a.rs"},
        TypeName{"text/x-rust", "a.rs"},
        TypeName{"text/x-go", "a.go"},
        TypeName{"application/x-desktop", "a.desktop"},
        TypeName{"text/x-patch", "a.diff"},
        TypeName{"text/x-diff", "a.diff"},
        TypeName{"text/csv", "a.csv"},
        TypeName{"text/tab-separated-values", "a.tsv"},
        TypeName{"application/sql", "a.sql"},
        TypeName{"text/x-lua", "a.lua"},
    };

    struct TypedKind {
      formats::FileKind kind;
      bool listed = false; // the type names the language; else the kind is only "text"
    };

    // The kind a content type names; the default kind when it names none.
    TypedKind kindOfType(std::string_view type) {
      if (type.empty()) {
        return {};
      }
      const auto* const found = std::ranges::find(kTypeNames, type, &TypeName::type);
      if (found != kTypeNames.end()) {
        return {.kind = formats::fileKind(found->name), .listed = true};
      }
      if (type.ends_with("+json")) {
        return {.kind = formats::fileKind("a.json"), .listed = true};
      }
      if (type.ends_with("+xml")) {
        return {.kind = formats::fileKind("a.xml"), .listed = true};
      }
      return contentTypeIsText(std::string(type)) ? TypedKind{.kind = formats::fileKind("a.txt")} : TypedKind{};
    }

    // Bytes that read as plain text: valid UTF-8 whose only control characters are horizontal and vertical tabs, line
    // breaks, form feeds and escapes.
    bool looksLikeText(std::string_view bytes) {
      return !hasBinaryControls(bytes) && formats::textFacts(bytes).validUtf8;
    }

    // The bytes without an incomplete UTF-8 sequence or a lone CR at their end, where a read limit may have cut.
    std::string_view wholeCharacters(std::string_view bytes) {
      bytes = wholeUtf8Characters(bytes);
      if (bytes.ends_with('\r')) {
        bytes.remove_suffix(1);
      }
      return bytes;
    }

    // LF, CRLF and CR each end a line; a last line without one counts too.
    std::size_t lineCount(std::string_view text) {
      std::size_t lines = 0;
      for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n' || (text[i] == '\r' && (i + 1 == text.size() || text[i + 1] != '\n'))) {
          ++lines;
        }
      }
      return lines + (!text.empty() && text.back() != '\n' && text.back() != '\r' ? 1 : 0);
    }

    TextDocument refusal(const FileError& error) {
      TextDocument out;
      switch (error.kind) {
      case FileErrorKind::Cancelled:
        out.state = TextDocumentState::Cancelled;
        break;
      case FileErrorKind::Changed:
        out.state = TextDocumentState::Changed;
        break;
      default:
        out.state = TextDocumentState::Unreadable;
        out.message = error.message;
        break;
      }
      return out;
    }

    // `charset` and `charsets` are those of an encoding chosen for the bytes, which the choice may be changed from.
    TextDocument hexDocument(
        const UserFileContent& content, const formats::FileKind& kind, std::string charset = {},
        std::vector<std::string> charsets = {}
    ) {
      auto dump = formats::hexDump(content.bytes);
      const bool cut = content.truncated || dump.bytesCapped;
      return {
          .state = TextDocumentState::NotText,
          .document = std::make_shared<const formats::StyledDocument>(std::move(dump)),
          .kind = kind,
          .facts =
              {.bytes = content.bytes.size(),
               .lines = 0,
               .text = {},
               .cut = cut,
               .encoding = TextEncoding::Utf8,
               .charset = std::move(charset),
               .charsets = std::move(charsets)},
          .identity = content.identity,
          .message = {},
          .unknownLanguage = false,
          .shownText = nullptr,
      };
    }

    TextDocument stateDocument(TextDocumentState state, std::string message = {}) {
      TextDocument out;
      out.state = state;
      out.message = std::move(message);
      return out;
    }

    struct TextReading {
      std::optional<std::string> converted; // the UTF-8 text of bytes read in another encoding
      std::string charset;                  // empty: no encoding reads the bytes
      std::vector<std::string> charsets;
    };

    // The encoding the bytes are read as and the text it gives. `textual`: the file's kind or type allows legacy
    // encodings; Unicode forms need no such leave. A refused private key or a failed `chosen` encoding is the
    // document to return.
    std::expected<TextReading, TextDocument>
    readAs(const UserFileContent& content, bool textual, std::string_view chosen) {
      auto names = charsetCandidates(content.bytes, content.truncated);
      if (!names && !chosen.empty()) {
        names = std::vector<std::string>{}; // the detector failed, but the choice needs no candidates
      }
      if (!names) {
        // The encoding row stays, to choose an encoding by hand.
        auto failed = stateDocument(TextDocumentState::Unreadable, names.error());
        failed.facts.bytes = content.bytes.size();
        failed.facts.charset = "UTF-8";
        return std::unexpected(std::move(failed));
      }
      if (!names->empty() && !names->front().starts_with("UTF-") && !textual) {
        names->clear(); // bytes of a picture or sound that happen to be free of control characters
      }
      TextReading out{.converted = std::nullopt, .charset = {}, .charsets = std::move(*names)};
      out.charset =
          chosen.empty() ? (out.charsets.empty() ? std::string() : out.charsets.front()) : std::string(chosen);
      if (out.charset.empty() || (chosen.empty() && out.charset == "UTF-8")) {
        return out;
      }
      auto text = decodeCharset(content.bytes, out.charset, content.truncated);
      if (!text) {
        auto failed = stateDocument(TextDocumentState::NotInEncoding, text.error());
        failed.facts.bytes = content.bytes.size();
        failed.facts.charset = out.charset;
        failed.facts.charsets = std::move(out.charsets);
        return std::unexpected(std::move(failed));
      }
      if (out.charset != "UTF-8" || !chosen.empty()) {
        out.converted = std::move(*text);
      }
      if (out.converted && containsPrivateKey(*out.converted)) {
        return std::unexpected(stateDocument(TextDocumentState::PrivateKey));
      }
      return out;
    }
  } // namespace

  TextDocument textDocument(std::expected<UserFileContent, FileError> read, const TextRequest& request) {
    const auto [name, contentType, chosen, presentation, limits] = request;
    if (!read) {
      return refusal(read.error());
    }
    const auto& content = *read;
    if (containsPrivateKey(content.bytes)) {
      TextDocument refused;
      refused.state = TextDocumentState::PrivateKey;
      return refused;
    }
    if (isKeyContentType(contentType) && !looksLikePemText(content.bytes, content.truncated)) {
      TextDocument refused;
      refused.state = TextDocumentState::Container;
      return refused;
    }
    // Wide text read as bytes or in another encoding is NUL bytes between characters: a key in it is refused, found
    // with them left out, before any text or hex is made.
    if (detectWideText(content.bytes)) {
      std::string stripped(content.bytes);
      std::erase(stripped, '\0');
      if (containsPrivateKey(stripped)) {
        return stateDocument(TextDocumentState::PrivateKey);
      }
    }
    auto kind = formats::fileKind(name);
    bool unknown = false;
    if (kind.content == formats::ContentKind::Other) {
      const auto typed = kindOfType(contentType);
      kind = typed.kind;
      unknown = !typed.listed;
    }
    const bool typeAllows =
        contentType.empty() || contentType == "application/octet-stream" || contentTypeIsText(std::string(contentType));
    auto read8 = readAs(content, kind.content == formats::ContentKind::Text || typeAllows, chosen);
    if (!read8) {
      return std::move(read8.error());
    }
    const auto& [converted, charset, charsets] = *read8;
    if (!converted && chosen.empty() && charset.empty()) {
      // A NUL byte or other control characters in bytes that no listed encoding reads: bytes, not text. Valid UTF-8
      // keeps its reading, control characters and all.
      if (!formats::textFacts(content.truncated ? wholeUtf8Characters(content.bytes) : content.bytes).validUtf8) {
        return hexDocument(content, kind);
      }
    }
    const auto encoding = textEncodingOfCharset(charset.empty() ? "UTF-8" : charset).value_or(TextEncoding::Utf8);
    const std::string_view source = converted ? std::string_view(*converted) : std::string_view(content.bytes);
    const auto text = content.truncated ? wholeCharacters(source) : source;
    if (kind.content == formats::ContentKind::Other && looksLikeText(text)) {
      kind = formats::fileKind("a.txt");
      unknown = true;
    }
    // A file of only a byte order mark is an empty text whatever it is called.
    if (!content.bytes.empty() && (text.empty() || text == "\xEF\xBB\xBF")) {
      kind = formats::fileKind("a.txt");
      unknown = true;
    }
    // Bytes that are valid text are text whatever the name says, unless the system's type itself says a picture, sound
    // or other binary kind; only bytes that are not text take a hex dump under a name alone. Text a legacy encoding
    // reads is text by the same rule; UTF-16 and UTF-32 text is not taken for text by its bytes under another name.
    const bool legacy = converted && !textEncodingOfCharset(charset);
    if (kind.content != formats::ContentKind::Text
        && typeAllows
        && (legacy || (encoding == TextEncoding::Utf8 && looksLikeText(text)))) {
      kind = formats::fileKind("a.txt");
      unknown = true;
    }
    if (kind.content != formats::ContentKind::Text || text.contains('\0')) {
      return chosen.empty() ? hexDocument(content, kind) : hexDocument(content, kind, charset, charsets);
    }
    auto document = presentation == TextPresentation::Source ? editing::sourceDocument(text, kind, limits)
                                                             : formats::styledText(text, kind, limits);
    const bool cut = content.truncated || document.bytesCapped || document.linesCapped;
    return {
        .state = cut ? TextDocumentState::Cut : TextDocumentState::Shown,
        .document = std::make_shared<const formats::StyledDocument>(std::move(document)),
        .kind = kind,
        .facts =
            {.bytes = content.bytes.size(),
             .lines = lineCount(text),
             .text = formats::textFacts(text),
             .cut = cut,
             .encoding = encoding,
             .charset = charset.empty() ? "UTF-8" : charset,
             .charsets = charsets},
        .identity = content.identity,
        .message = {},
        .unknownLanguage = unknown,
        .shownText = unknown ? std::make_shared<const std::string>(formats::styledShownText(text, limits)) : nullptr,
    };
  }

  void startTextDocumentLoad(
      Location location, const TextRequest& request, const CancelToken& token,
      std::move_only_function<void(TextDocument)> done
  ) {
    // The request's views end with this call; the closures own what they need.
    struct Owned {
      std::string name;
      std::string contentType;
      std::string charset;
      TextPresentation presentation;
      formats::StyledTextLimits limits;
    };
    Owned owned{
        .name = std::string(request.name),
        .contentType = std::string(request.contentType),
        .charset = std::string(request.charset),
        .presentation = request.presentation,
        .limits = request.limits
    };
    startUserFileRead(
        std::move(location), kTextDocumentReadBytes, token,
        [owned = std::move(owned), token,
         done = std::move(done)](std::expected<UserFileContent, FileError> read) mutable {
          runJob<TextDocument>(
              token,
              [read = std::move(read), owned = std::move(owned)] mutable {
                return textDocument(
                    std::move(read),
                    {.name = owned.name,
                     .contentType = owned.contentType,
                     .charset = owned.charset,
                     .presentation = owned.presentation,
                     .limits = owned.limits}
                );
              },
              [done = std::move(done)](JobResult<TextDocument> reply) mutable {
                done(reply ? std::move(*reply) : refusal(reply.error()));
              }
          );
        }
    );
  }
} // namespace luciole
