#pragma once

#include "ui/controls/flex.h"

#include <functional>
#include <string>
#include <vector>

class Label;
class Select;

namespace luciole {
  // The encodings a text can be read as and the one it is read as.
  struct ColumnPreviewEncoding {
    // Converter names, most likely first.
    std::vector<std::string> candidates = {}; // NOLINT(readability-redundant-member-init)
    std::string chosen = {}; // the encoding in use; empty for none // NOLINT(readability-redundant-member-init)
    bool operator==(const ColumnPreviewEncoding&) const = default;
  };

  // The row under a text preview's header that names the encoding the text is read as, on one line: a dropdown of the
  // encodings that read the whole file, most likely first, then "Other…", which puts a dropdown of every supported
  // encoding in its place, led by "Suggested…" to go back. The full list shows while the encoding in use is not among
  // the suggested ones and from the choice "Other…" until another is set. Choosing one calls onChosen; the row shows
  // the choice once its owner sets it. It stays out of layout while no encoding is set.
  class ColumnPreviewEncodingRow final : public Flex {
  public:
    // The encodings listed in the full list are those of supportedCharsets().
    ColumnPreviewEncodingRow();
    ~ColumnPreviewEncodingRow() override;
    ColumnPreviewEncodingRow(const ColumnPreviewEncodingRow&) = delete;
    ColumnPreviewEncodingRow& operator=(const ColumnPreviewEncodingRow&) = delete;
    ColumnPreviewEncodingRow(ColumnPreviewEncodingRow&&) = delete;
    ColumnPreviewEncodingRow& operator=(ColumnPreviewEncodingRow&&) = delete;

    // Shows `encoding`, or hides the row when it names none. A list that is open closes when the encoding changes. The
    // full list is on show, instead of the suggested one, while the encoding in use is not among the candidates, and
    // from the choice "Other…" until another encoding is set.
    void setEncoding(const ColumnPreviewEncoding& encoding);
    // Ignores sizes that are not positive and finite.
    void setTextSize(float size);
    // The row is kept out of layout whatever it was given, for as long as `hidden`.
    void setHidden(bool hidden);
    // Whether a dropdown takes the keyboard when it is clicked or reached with Tab; off, a click opens it and leaves
    // the keyboard where it was.
    void setFocusable(bool focusable);

    const ColumnPreviewEncoding& encoding() const noexcept { return m_encoding; }
    bool otherShown() const noexcept { return m_other; }
    const Label& label() const noexcept { return *m_label; }
    Select& candidateSelect() const noexcept { return *m_candidates; }
    Select& otherSelect() const noexcept { return *m_all; }

    // An encoding was chosen that is not the one in use, by its converter name.
    std::function<void(const std::string& charset)> onChosen;

  private:
    void apply();
    bool notSuggested() const;
    void candidateChosen(std::size_t index);
    void allChosen(std::size_t index);

    ColumnPreviewEncoding m_encoding;
    Label* m_label = nullptr;
    Select* m_candidates = nullptr;
    Select* m_all = nullptr;
    bool m_other = false;
    bool m_hidden = false;
    float m_textSize = 0;
  };
} // namespace luciole
