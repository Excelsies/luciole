#include "browser/selection_size_note.h"

#include "i18n/i18n.h"

#include <format>

namespace luciole {
  std::string selectionSizeNote(const SelectionSummary& summary) {
    if (summary.unknownSizes == 0) {
      return {};
    }
    return i18n::tr(
        summary.unknownSizes == 1 ? "browser.selection-size-note.not-counted-one"
                                  : "browser.selection-size-note.not-counted-many",
        "unknown", summary.unknownSizes, "files", summary.files
    );
  }
} // namespace luciole
