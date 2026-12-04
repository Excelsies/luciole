#include "ui/workbench/column_preview_charsets.h"

#include <algorithm>

namespace luciole {
  std::string_view ColumnPreviewCharsets::of(std::string_view file, const ColumnPreviewFileStamp& stamp) const {
    const auto found = std::ranges::find(m_chosen, file, &Choice::file);
    return found == m_chosen.end() || found->stamp != stamp ? std::string_view() : std::string_view(found->charset);
  }

  void
  ColumnPreviewCharsets::choose(std::string_view file, const ColumnPreviewFileStamp& stamp, std::string_view charset) {
    const auto found = std::ranges::find(m_chosen, file, &Choice::file);
    if (found != m_chosen.end()) {
      m_chosen.erase(found);
    }
    if (charset.empty()) {
      return;
    }
    m_chosen.push_back({.file = std::string(file), .stamp = stamp, .charset = std::string(charset)});
    if (m_chosen.size() > kLimit) {
      m_chosen.pop_front();
    }
  }
} // namespace luciole
