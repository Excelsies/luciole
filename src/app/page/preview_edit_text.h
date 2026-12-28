#pragma once

#include "app/page/preview_edit_session.h"
#include "editing/source_lines.h"
#include "editing/text_buffer.h"
#include "formats/text_facts.h"
#include "fs/cancel_token.h"
#include "fs/file_error.h"
#include "fs/location.h"
#include "fs/user_file_save.h"

#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

class CodeEditorView;

namespace luciole {
  inline constexpr std::string_view kTooLargeToEditKey = "editing.unavailable.too-large";
  inline constexpr std::string_view kCharacterNotInEncodingKey = "editing.save.character-not-in-charset";
  inline constexpr std::string_view kChangesUneditedPartsKey = "editing.notice.changes-unedited-parts";

  // A text file read whole for editing: its text, the facts that write it back, and the revision read.
  struct EditableText {
    editing::TextBuffer buffer;
    formats::TextFacts facts;
    UserFileIdentity identity;
    std::filesystem::path place; // the file its name led to
    std::string charset;         // the converter's name of the encoding the file is in; empty for UTF-8
    bool byteOrderMark = false;  // the file starts with the mark of its UTF-16 or UTF-32 form
  };

  // Why a save could not replace the file, as the edit bar says it before editing starts; none for a file that is gone
  // or cannot be inspected, which the read then names. With a name the sentence is about that file and not "this file".
  std::optional<std::string> editRefusal(const Location& location, std::string_view name = {});
  // A read for editing that failed, as one sentence.
  std::string readRefusal(const FileError& error, std::string_view name = {});
  // The lines of a text file. LF, CRLF and CR each end one; a last line without one counts too.
  FileShape textShape(std::string_view bytes);

  // Blocking; run on a worker. Refuses, without reading, a file a save may not replace (userFileSaveRefusal). Then
  // reads the whole file, at most editing::kEditByteLimit bytes, and takes it for editing when all of it was read, it
  // holds no private key material and it is text the buffer accepts (no NUL, no line over editing::kEditLineBytes).
  // The text is UTF-8, or the whole file read as `charset` when that is not UTF-8 and writing it back gives exactly the
  // bytes read (writesBackUnchanged). Otherwise one plain sentence says why not.
  std::expected<EditableText, std::string>
  readEditableText(const Location& location, const CancelToken& token, std::string_view charset = {});

  // readEditableText on a worker; done runs on the calling thread's main context, also after cancellation.
  void startEditableTextRead(
      Location location, const CancelToken& token, std::string charset,
      std::move_only_function<void(std::expected<EditableText, std::string>)> done
  );

  // The notice for a file with mixed line endings: a save writes `ending`, its most common one, throughout.
  std::string mixedEndingsNotice(formats::LineEnding ending);

  // One plain sentence for a save that did not go as asked; empty for Saved.
  std::string saveSentence(const UserFileSaveResult& result);

  // A text file edited in the code editor: its lines in a buffer, styled as source by the kind its name gives, and
  // written back in the encoding it was read in, with the line endings, byte order mark and final newline it had.
  class TextEditSession final : public PreviewEditSession {
  public:
    TextEditSession(EditableText text, std::string_view name);
    ~TextEditSession() override;
    TextEditSession(const TextEditSession&) = delete;
    TextEditSession& operator=(const TextEditSession&) = delete;
    TextEditSession(TextEditSession&&) = delete;
    TextEditSession& operator=(TextEditSession&&) = delete;

    std::unique_ptr<Node> makeView(TextClipboard& clipboard, PreviewEditEvents events) override;
    void dropView() override;
    InputArea* focusArea() const override;
    bool key(const InputArea::KeyData& key) override;
    void setShown(bool shown) override;
    void update(float textSize) override;
    bool modified() const override { return m_buffer.modified(); }
    std::uint64_t revision() const override { return m_buffer.revision(); }
    // In the file's own encoding; refused with a sentence naming the first character the encoding does not have.
    std::expected<std::string, std::string> fileBytes() const override;
    std::string_view charset() const override { return m_charset; }
    void saved(std::uint64_t revision) override;
    // Both are of the text, whose lines the bytes of UTF-16 would not tell: the save wrote what it is now.
    FileShape shape(std::string_view /*bytes*/) const override { return openedShape(); }
    FileShape openedShape() const override;

  private:
    editing::TextBuffer m_buffer;
    formats::TextFacts m_facts;
    std::string m_charset;
    bool m_byteOrderMark = false;
    editing::SourceStyles m_styles; // over m_buffer, which never moves
    CodeEditorView* m_view = nullptr;
    float m_textSize = 0;
    bool m_shown = true;
  };
} // namespace luciole
