#include "browser/selection_size_note.h"

#include "i18n/i18n.h"

#include <format>

namespace luciole {
  std::string selectionSizeNote(const SelectionSummary& summary) {
    if (summary.unknownSizes == 0) {
      return {};
    }
    return i18n::trp(
        "browser.selection-size-note.not-counted", static_cast<long>(summary.unknownSizes), "files", summary.files
    );
  }
} // namespace luciole
