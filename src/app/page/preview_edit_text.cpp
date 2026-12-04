#include "app/page/preview_edit_text.h"

#include "formats/file_kind.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "imaging/text_charset.h"
#include "imaging/text_encoding.h"
#include "model/private_key.h"
#include "ui/controls/code_editor_view.h"

#include <format>
#include <glib.h>
#include <optional>
#include <utility>

namespace luciole {
  namespace {
    using Status = UserFileSaveStatus;

    // A system message as the end of a sentence: without a final period, which the sentence adds.
    std::string_view clause(std::string_view message) {
      while (message.ends_with('.')) {
        message.remove_suffix(1);
      }
      return message;
    }

    // A non-local file is refused before the read, so an unsupported read is a file that is not regular.
    std::string readRefusal(const FileError& error) {
      switch (error.kind) {
      case FileErrorKind::Unsupported:
        return i18n::tr("app.preview-edit-text.only-regular-files-can-be-edited");
      case FileErrorKind::Changed:
        return i18n::tr("app.preview-edit-text.file-changed-while-it-was-read");
      case FileErrorKind::Cancelled:
        return i18n::tr("common.cancelled-sentence");
      default:
        return i18n::tr("app.preview-edit-text.this-file-cannot-be-read-reason", "reason", clause(error.message));
      }
    }

    // Why a save could not replace the file, as the edit bar says it before editing starts; none for a file that is
    // gone or cannot be inspected, which the read then names.
    std::optional<std::string> editRefusal(const Location& location) {
      const auto refused = userFileSaveRefusal(location);
      if (!refused) {
        return std::nullopt;
      }
      switch (refused->status) {
      case Status::ReadOnlyFile:
        return i18n::tr("app.preview-edit-text.this-file-is-read-only");
      case Status::ReadOnlyFolder:
        return i18n::tr("app.preview-edit-text.folder-of-this-file-is-read-only");
      case Status::HardLinked:
        return i18n::tr("app.preview-edit-text.this-file-has-other-hard-links");
      case Status::NotLocal:
        return i18n::tr("app.preview-edit-text.only-local-files-can-be-edited");
      case Status::NotRegularFile:
        return i18n::tr("app.preview-edit-text.only-regular-files-can-be-edited");
      default:
        return std::nullopt;
      }
    }

    // The kind the name gives, plain text for a name that gives no text kind.
    formats::FileKind kindOf(std::string_view name) {
      auto kind = formats::fileKind(name);
      return kind.content == formats::ContentKind::Text ? kind : formats::fileKind("a.txt");
    }

    // "U+0151", "U+1F600": at least four hexadecimal digits.
    std::string codePointText(char32_t codePoint) {
      return std::format("U+{:04X}", static_cast<std::uint32_t>(codePoint));
    }

    std::string_view endingName(formats::LineEnding ending) {
      switch (ending) {
      case formats::LineEnding::CrLf:
        return "CRLF";
      case formats::LineEnding::Cr:
        return "CR";
      case formats::LineEnding::Lf:
      case formats::LineEnding::None:
        return "LF";
      }
      return "LF";
    }
  } // namespace

  namespace {
    // The editor's text and facts of `text`, UTF-8 read from a file in `charset` (empty for UTF-8) whose revision is
    // `identity`.
    std::expected<EditableText, std::string>
    editableOf(std::string_view text, const UserFileIdentity& identity, std::string_view charset, bool byteOrderMark) {
      const auto facts = formats::textFacts(text);
      auto buffer = editing::TextBuffer::create(formats::editorText(text));
      if (!buffer) {
        return std::unexpected(std::move(buffer.error()));
      }
      return EditableText{
          .buffer = std::move(*buffer),
          .facts = facts,
          .identity = identity,
          .charset = std::string(charset),
          .byteOrderMark = byteOrderMark,
      };
    }

    // The file read through `charset`, a legacy encoding or a Unicode form: all of it must read as that encoding and
    // be written back as the very same bytes.
    std::expected<EditableText, std::string> editableThrough(const UserFileContent& read, std::string_view charset) {
      const auto text = decodeCharset(read.bytes, charset, false);
      if (!text) {
        return std::unexpected(text.error());
      }
      if (containsPrivateKey(*text)) {
        return std::unexpected(i18n::tr("app.preview-edit-text.this-file-holds-private-key"));
      }
      if (!writesBackUnchanged(read.bytes, *text, charset)) {
        return std::unexpected(i18n::tr(kChangesUneditedPartsKey));
      }
      return editableOf(*text, read.identity, charset, startsWithByteOrderMark(read.bytes, charset));
    }
  } // namespace

  std::expected<EditableText, std::string>
  readEditableText(const Location& location, const CancelToken& token, std::string_view charset) {
    // The checks that need no read come first, so a file they refuse is not read.
    if (auto refused = editRefusal(location)) {
      return std::unexpected(std::move(*refused));
    }
    auto read = readUserFile(location, editing::kEditByteLimit, token);
    if (!read) {
      return std::unexpected(readRefusal(read.error()));
    }
    if (read->truncated) {
      return std::unexpected(i18n::tr(kTooLargeToEditKey));
    }
    if (containsPrivateKey(read->bytes)) {
      return std::unexpected(i18n::tr("app.preview-edit-text.this-file-holds-private-key"));
    }
    if (!charset.empty() && textEncodingOfCharset(charset) != TextEncoding::Utf8) {
      return editableThrough(*read, charset);
    }
    // The loader shows such text converted; saving it would rewrite the file as UTF-8, so it is not offered.
    if (const auto wide = detectWideText(read->bytes)) {
      return std::unexpected(
          i18n::tr(
              "app.preview-edit-text.this-file-is-encoding-text-which-cannot", "encoding",
              textEncodingName(wide->encoding)
          )
      );
    }
    if (!formats::textFacts(read->bytes).validUtf8) {
      return std::unexpected(i18n::tr("app.preview-edit-text.this-file-is-not-utf-8-text"));
    }
    return editableOf(read->bytes, read->identity, {}, false);
  }

  void startEditableTextRead(
      Location location, const CancelToken& token, std::string charset,
      std::move_only_function<void(std::expected<EditableText, std::string>)> done
  ) {
    using Reply = std::expected<EditableText, std::string>;
    runJob<Reply>(
        token,
        [location = std::move(location), token, charset = std::move(charset)] {
          return readEditableText(location, token, charset);
        },
        [done = std::move(done)](JobResult<Reply> reply) mutable {
          done(reply ? std::move(*reply) : std::unexpected(readRefusal(reply.error())));
        }
    );
  }

  std::string mixedEndingsNotice(formats::LineEnding ending) {
    return i18n::tr("app.preview-edit-text.this-file-mixes-line-endings-saving-writes", "ending", endingName(ending));
  }

  std::string saveSentence(const UserFileSaveResult& result) {
    switch (result.status) {
    case Status::Saved:
      return {};
    case Status::SavedNotFlushed:
      return i18n::tr("app.preview-edit-text.file-was-saved-but-it-may-not");
    case Status::ChangedOnDisk:
      return i18n::tr("app.preview-edit-text.file-changed-on-disk-since-it-was");
    case Status::ReadOnlyFile:
      return i18n::tr("app.preview-edit-text.file-is-read-only-so-it-was");
    case Status::ReadOnlyFolder:
      return i18n::tr("app.preview-edit-text.folder-is-read-only-so-file-was");
    case Status::HardLinked:
      return i18n::tr("app.preview-edit-text.file-has-other-hard-links-so-it");
    case Status::NotRegularFile:
      return i18n::tr("app.preview-edit-text.only-regular-files-can-be-saved");
    case Status::OwnerNotKept:
      return i18n::tr("app.preview-edit-text.file-s-owner-or-permissions-could-not");
    case Status::AttributesNotKept:
      return i18n::tr("app.preview-edit-text.file-s-extended-attributes-could-not-be");
    case Status::NoSpace:
      return i18n::tr("app.preview-edit-text.there-is-no-space-left-on-disk");
    case Status::Cancelled:
      return i18n::tr("app.preview-edit-text.save-was-cancelled");
    case Status::NotLocal:
      return i18n::tr("app.preview-edit-text.only-local-files-can-be-saved");
    case Status::Failed:
      return i18n::tr("app.preview-edit-text.the-file-was-not-saved-reason", "reason", clause(result.message));
    }
    return i18n::tr("app.preview-edit-text.the-file-was-not-saved-reason", "reason", clause(result.message));
  }

  TextEditSession::TextEditSession(EditableText text, std::string_view name)
      : m_buffer(std::move(text.buffer)), m_facts(text.facts), m_charset(std::move(text.charset)),
        m_byteOrderMark(text.byteOrderMark),
        m_styles(kindOf(name), m_buffer.lineCount(), [this](std::size_t index) { return m_buffer.line(index); }) {}

  TextEditSession::~TextEditSession() = default;

  std::unique_ptr<Node> TextEditSession::makeView(TextClipboard& clipboard, PreviewEditEvents events) {
    auto view = std::make_unique<CodeEditorView>(m_buffer, m_styles, clipboard, editing::detectIndent(m_buffer));
    view->onEdited = std::move(events.edited);
    view->onSaveRequested = std::move(events.saveRequested);
    view->onEscape = std::move(events.escape);
    view->onRefused = std::move(events.refused);
    view->onFrameNeeded = std::move(events.frameNeeded);
    view->modifiers = std::move(events.modifiers);
    if (m_textSize > 0) {
      view->setTextSize(m_textSize);
    }
    m_view = view.get();
    m_shown = true;
    return view;
  }

  void TextEditSession::dropView() { m_view = nullptr; }

  InputArea* TextEditSession::focusArea() const { return m_view != nullptr ? &m_view->inputArea() : nullptr; }

  bool TextEditSession::key(const InputArea::KeyData& key) { return m_view != nullptr && m_view->key(key); }

  void TextEditSession::setShown(bool shown) {
    if (m_view != nullptr && shown != m_shown) {
      m_shown = shown;
      m_view->setShown(shown);
    }
  }

  void TextEditSession::update(float textSize) {
    if (m_view == nullptr) {
      return;
    }
    if (textSize != m_textSize) {
      m_textSize = textSize;
      m_view->setTextSize(textSize);
    }
    if (m_shown) {
      m_view->update();
    }
  }

  std::expected<std::string, std::string> TextEditSession::fileBytes() const {
    auto utf8 = formats::fileBytes(m_buffer.text(), m_facts);
    if (m_charset.empty()) {
      return utf8;
    }
    auto bytes = encodeCharset(utf8, m_charset, m_byteOrderMark);
    if (bytes) {
      return std::move(*bytes);
    }
    // The place is told in the editor's lines, which end at LF whatever ending the file has.
    const auto inEditor = encodeCharset(m_buffer.text(), m_charset, m_byteOrderMark);
    const auto& missing = inEditor ? bytes.error() : inEditor.error();
    if (missing.kind != EncodeError::Kind::Character) {
      return std::unexpected(
          i18n::tr("app.preview-edit-text.this-system-cannot-write-charset-text", "charset", charsetLabel(m_charset))
      );
    }
    // A control, format or unassigned character shows as nothing: the code point names it alone.
    if (g_unichar_isprint(static_cast<gunichar>(missing.codePoint)) == FALSE) {
      return std::unexpected(
          i18n::tr(
              "app.preview-edit-text.code-point-on-line-is-not-in-charset", "code", codePointText(missing.codePoint),
              "line", std::to_string(missing.line), "charset", charsetLabel(m_charset)
          )
      );
    }
    return std::unexpected(
        i18n::tr(
            kCharacterNotInEncodingKey, "character", missing.character, "code", codePointText(missing.codePoint),
            "line", std::to_string(missing.line), "charset", charsetLabel(m_charset)
        )
    );
  }

  FileShape TextEditSession::shape(std::string_view bytes) const {
    std::size_t lines = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
      if (bytes[i] == '\n' || (bytes[i] == '\r' && (i + 1 == bytes.size() || bytes[i + 1] != '\n'))) {
        ++lines;
      }
    }
    const bool open = !bytes.empty() && bytes.back() != '\n' && bytes.back() != '\r';
    return {.lines = lines + (open ? 1 : 0), .cells = std::nullopt};
  }

  void TextEditSession::saved(std::uint64_t revision) {
    // A state undone and replaced since the save began cannot be marked; the text then stays modified.
    (void)m_buffer.markSaved(revision);
  }
} // namespace luciole
