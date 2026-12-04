#include "ui/workbench/column_preview_charsets.h"

#include <algorithm>

namespace luciole {
  std::string_view ColumnPreviewCharsets::of(std::string_view file) const {
    const auto found = std::ranges::find(m_chosen, file, &std::pair<std::string, std::string>::first);
    return found == m_chosen.end() ? std::string_view() : std::string_view(found->second);
  }

  void ColumnPreviewCharsets::choose(std::string_view file, std::string_view charset) {
    const auto found = std::ranges::find(m_chosen, file, &std::pair<std::string, std::string>::first);
    if (found != m_chosen.end()) {
      m_chosen.erase(found);
    }
    m_chosen.emplace_back(file, charset);
    if (m_chosen.size() > kLimit) {
      m_chosen.pop_front();
    }
  }
} // namespace luciole
