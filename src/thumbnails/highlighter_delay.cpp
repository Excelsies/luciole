#include "thumbnails/highlighter_delay.h"

#include <glib.h>
#include <utility>

namespace luciole {
  HighlighterDelay::HighlighterDelay(std::chrono::milliseconds delay) : m_delay(delay) {}

  HighlighterDelay::~HighlighterDelay() { cancel(); }

  void HighlighterDelay::arm(std::move_only_function<void()> start) {
    cancel();
    m_start = std::move(start);
    m_source = g_timeout_add(
        static_cast<guint>(m_delay.count()),
        [](gpointer data) -> gboolean {
          auto& self = *static_cast<HighlighterDelay*>(data);
          self.m_source = 0;
          // The start may arm this again or destroy it, so it leaves the member first and nothing follows its call.
          auto start = std::move(self.m_start);
          self.m_start = nullptr;
          start();
          return G_SOURCE_REMOVE;
        },
        this
    );
  }

  void HighlighterDelay::cancel() {
    if (m_source != 0) {
      if (GSource* source = g_main_context_find_source_by_id(nullptr, m_source)) {
        g_source_destroy(source);
      }
      m_source = 0;
    }
    m_start = nullptr;
  }
} // namespace luciole
