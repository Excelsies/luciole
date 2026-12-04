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
    std::vector<std::string> candidates =
        {};                  // converter names, most likely first // NOLINT(readability-redundant-member-init)
    std::string chosen = {}; // the encoding in use; empty for none // NOLINT(readability-redundant-member-init)
    bool operator==(const ColumnPreviewEncoding&) const = default;
  };

  // The row under a text preview's header that names the encoding the text is read as: a dropdown of the encodings
  // that read the whole file, most likely first, then "Other…", which brings up a second dropdown of every supported
  // encoding, on a line of its own where the pane is too narrow for both. Choosing one calls onChosen; the row shows
  // the choice once its owner sets it. It stays out of layout while no encoding is set.
  class ColumnPreviewEncodingRow final : public Flex {
  public:
    // The encodings listed in the second dropdown are those of supportedCharsets().
    ColumnPreviewEncodingRow();
    ~ColumnPreviewEncodingRow() override;
    ColumnPreviewEncodingRow(const ColumnPreviewEncodingRow&) = delete;
    ColumnPreviewEncodingRow& operator=(const ColumnPreviewEncodingRow&) = delete;
    ColumnPreviewEncodingRow(ColumnPreviewEncodingRow&&) = delete;
    ColumnPreviewEncodingRow& operator=(ColumnPreviewEncodingRow&&) = delete;

    // Shows `encoding`, or hides the row when it names none. A list that is open closes when the encoding changes. The
    // second dropdown is on show while the encoding in use is not among the candidates, and from the choice "Other…"
    // until another encoding is set.
    void setEncoding(const ColumnPreviewEncoding& encoding);
    // Ignores sizes that are not positive and finite.
    void setTextSize(float size);
    // The row is kept out of layout whatever it was given, for as long as `hidden`.
    void setHidden(bool hidden);

    const ColumnPreviewEncoding& encoding() const noexcept { return m_encoding; }
    bool otherShown() const noexcept { return m_other; }
    const Label& label() const noexcept { return *m_label; }
    Select& candidateSelect() const noexcept { return *m_candidates; }
    Select& otherSelect() const noexcept { return *m_all; }

    // An encoding was chosen that is not the one in use, by its converter name.
    std::function<void(const std::string& charset)> onChosen;

  private:
    void apply();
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
