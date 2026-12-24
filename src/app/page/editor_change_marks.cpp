#include "app/page/editor_change_marks.h"

#include "core/log.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"
#include "incant/edited_text.h"
#include "model/private_key.h"
#include "ui/controls/engine_editor_view.h"

#include <algorithm>
#include <glib.h>
#include <ranges>
#include <utility>
#include <variant>
#include <vector>

namespace luciole {
  namespace {
    constexpr Logger kLog("changes");

    bool mayCompare(const std::string& text) {
      return !containsPrivateKey(text) && g_utf8_validate_len(text.data(), text.size(), nullptr) != FALSE;
    }

    std::vector<EditorLineMark> marksOf(const std::vector<incant::Change>& changes) {
      std::vector<EditorLineMark> out;
      const auto count = std::min(changes.size(), incant::kMarkLimit / 2);
      out.reserve(count);
      for (const auto& change : changes | std::views::take(count)) {
        const bool added = change.olderCount == 0;
        const bool removed = change.newerCount == 0;
        out.push_back({
            .first = change.newerFirst,
            .count = change.newerCount,
            .kind = added ? EditorMarkKind::Added
                : removed ? EditorMarkKind::Removed
                          : EditorMarkKind::Changed,
            .message = i18n::tr(
                added         ? "editing.changes.added"
                    : removed ? "editing.changes.removed"
                              : "editing.changes.changed"
            ),
        });
      }
      return out;
    }
  } // namespace

  EditorChangeMarks::EditorChangeMarks(
      EngineEditorView& view, incant::EditedText& text, std::shared_ptr<incant::Engine> engine, Location file,
      std::chrono::milliseconds pause
  )
      : m_view(view), m_text(text), m_engine(std::move(engine)), m_file(std::move(file)), m_interval(pause) {
    m_extension = m_view.extend({
        .changed = [this](std::uint64_t) { changed(); },
        .saved = [this] { read(holdsCommitted()); },
    });
    m_edited = m_text.modified();
    read(m_edited);
  }

  EditorChangeMarks::~EditorChangeMarks() {
    m_token.cancel();
    m_view.retract(m_extension);
  }

  // Blocking; runs on a worker.
  EditorChangeMarks::Found
  EditorChangeMarks::look(const Location& file, const std::string& known, bool wanted, const CancelToken& token) {
    Found out;
    const auto path = file.isNative() ? file.nativePath() : std::nullopt;
    if (!path) {
      return out;
    }
    out.status = git::examine(*path, token);
    const bool changed = out.status.state == git::FileState::Changed;
    const bool wants = changed || (wanted && out.status.state == git::FileState::Unchanged);
    if (!wants || out.status.object == known || out.status.size > kMarkedChangesByteLimit) {
      return out;
    }
    auto committed = git::readCommitted(out.status, kMarkedChangesByteLimit, token);
    if (committed && committed->bytes && mayCompare(*committed->bytes)) {
      out.committed = std::move(committed->bytes);
    } else if (!committed && !token.cancelled()) {
      kLog.warn("the changes in {} are not marked: {}", *path, committed.error().detail);
    }
    return out;
  }

  void EditorChangeMarks::read(bool wanted) {
    m_token.cancel(); // what is being read is older than what is asked for
    m_token = CancelToken{};
    m_reading = true;
    m_edited = false;
    runJob<Found>(
        m_token,
        [file = m_file, known = m_object, wanted, token = m_token] { return look(file, known, wanted, token); },
        [this, alive = std::weak_ptr<int>(m_alive), token = m_token](JobResult<Found> result) {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          m_reading = false;
          if (result) {
            found(std::move(*result));
          }
        }
    );
  }

  void EditorChangeMarks::found(Found found) {
    m_status = std::move(found.status);
    const bool same = m_status.state == git::FileState::Unchanged && !m_text.modified();
    const bool known = m_older && m_status.object == m_object;
    if (same || (!found.committed && !known)) {
      m_older.reset();
      m_object.clear();
      m_comparing = false;
      m_view.setLineMarks(m_extension, m_text.revision(), {});
    } else if (found.committed) {
      m_older = std::make_unique<incant::Document>(m_engine);
      m_object = m_status.object;
      m_comparing = true;
      // No name, so that the engine does not read the text for its colors.
      m_older->send(incant::request::open({}, std::move(*found.committed)), [this](const incant::Reply& reply) {
        m_comparing = false;
        if (std::holds_alternative<incant::Opened>(reply)) {
          compare();
        }
      });
    } else {
      compare();
    }
    if (std::exchange(m_edited, false)) {
      changed();
    }
  }

  void EditorChangeMarks::changed() {
    if (m_reading) {
      m_edited = true;
    } else if (m_older) {
      m_pause.start(m_interval, [this] { compare(); });
    } else if (m_status.state == git::FileState::Unchanged && m_status.size <= kMarkedChangesByteLimit) {
      read(true);
    }
  }

  void EditorChangeMarks::compare() {
    if (m_comparing || !m_older || m_text.closed()) {
      return;
    }
    m_comparing = true;
    m_text.ask(
        incant::request::compare(m_older->number(), false),
        [this, alive = std::weak_ptr<int>(m_alive), revision = m_text.revision(),
         object = m_object](const incant::Reply& reply) {
          if (alive.expired()) {
            return;
          }
          m_comparing = false;
          if (const auto* changes = std::get_if<incant::Changes>(&reply); changes != nullptr && object == m_object) {
            m_view.setLineMarks(m_extension, revision, marksOf(changes->changes));
          }
          if (revision != m_text.revision() && !m_pause.active()) {
            compare(); // the one asked for meanwhile
          }
        }
    );
  }
} // namespace luciole
