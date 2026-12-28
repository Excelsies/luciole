#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_table.h"
#include "app/page/preview_edit_text.h"
#include "fs/directory_entries.h"
#include "i18n/i18n.h"
#include "thumbnails/table_loader.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>

// The controller's offer: a shown file is read for editing as a table or as text, in the encoding the preview shows
// it in, so the bar says whether it can be edited before the button is pressed; and a table's open cell field
// commits before anything asks about changes.
namespace luciole {
  namespace {
    // The same entry with the same facts; names are compared before the locations, which cost more.
    bool sameListing(const DirectoryEntry& a, const DirectoryEntry& b) {
      return a.name == b.name
          && a.size == b.size
          && a.modifiedSeconds == b.modifiedSeconds
          && a.location() == b.location();
    }

    // What is read of a text file for the text engine; none when the built-in editor takes the file.
    enum class EngineRead : std::uint8_t { None, Probe, Whole };

    // Reads a file for editing on a worker: a CSV or TSV file as a table, any other as text for the editor it opens
    // in. `done` takes any of the answers on the main context, also after cancellation.
    // The text is read as `charset`, the encoding the preview shows it in; a table is always UTF-8.
    template <typename Done>
    void startEditableRead(
        const DirectoryEntry& entry, const CancelToken& token, std::string charset, EngineRead engine, Done done
    ) {
      const auto table = tableSource(entry.name, entry.contentType.value_or(""));
      if (table) {
        startEditableTableRead(entry.location(), table == TableSource::Tsv, token, std::move(done));
      } else if (engine != EngineRead::None) {
        startEngineFileRead(entry.location(), token, engine == EngineRead::Probe, std::move(done));
      } else {
        startEditableTextRead(entry.location(), token, std::move(charset), std::move(done));
      }
    }
  } // namespace

  void PreviewEditController::offer(const DirectoryEntry* entry) {
    if ((entry == nullptr && !m_offer) || (entry != nullptr && m_offer && sameListing(m_offer->entry, *entry))) {
      return;
    }
    m_probe.cancel();
    if (m_opening) {
      m_opening->cancel();
      m_opening.reset();
      m_engineOpening.reset();
      if (entry == nullptr || !awaits(entry->location())) {
        stopWaiting(); // another file was chosen
      }
    }
    m_offer.reset();
    if (entry != nullptr && !m_session) {
      m_offer = Offer{.entry = *entry, .checked = false, .reason = {}, .probes = false};
      const auto table = tableSource(entry->name, entry->contentType.value_or(""));
      if (entry->symlink || entry->type == FileType::Symlink) {
        m_offer->checked = true;
        m_offer->reason = i18n::tr(kLinkReadOnlyKey);
      } else if (table == TableSource::Xlsx || table == TableSource::Ods) {
        m_offer->checked = true;
        m_offer->reason = i18n::tr(kSpreadsheetReadOnlyKey);
      } else if (auto refusal = tooLarge(*entry); !refusal.empty()) {
        m_offer->checked = true;
        m_offer->reason = std::move(refusal);
      } else {
        m_offer->probes = true;
        startProbe();
      }
      if (m_offer->checked && awaits(entry->location())) {
        stopWaiting(); // it cannot be edited, and the bar says why
      }
    }
    refresh();
  }

  // The same checks as enabling, so the button says why before it is pressed. A file for the text engine, which may be
  // large, is judged by its start.
  void PreviewEditController::startProbe() {
    m_probe = CancelToken{};
    startEditableRead(
        m_offer->entry, m_probe, m_shownEncoding, engineFor(m_offer->entry) ? EngineRead::Probe : EngineRead::None,
        [this, alive = std::weak_ptr<int>(m_alive), token = m_probe](auto read) {
          if (alive.expired() || token.cancelled() || !m_offer) {
            return;
          }
          m_offer->checked = true;
          m_offer->reason = read ? std::string() : std::move(read.error());
          if (awaits(m_offer->entry.location())) {
            enable();
            if (!m_opening) {
              stopWaiting(); // it cannot be edited, and the bar says why
            }
          }
          refresh();
          m_hooks.frameNeeded();
        }
    );
  }

  // The encoding the file is shown in changed: what the read finds of it may differ.
  void PreviewEditController::restartProbe() {
    if (m_offer && m_offer->probes && !m_session) {
      m_probe.cancel();
      if (m_opening) {
        m_opening->cancel();
        m_opening.reset();
        m_engineOpening.reset();
        if (!awaits(m_offer->entry.location())) {
          stopWaiting();
        }
      }
      m_offer->checked = false;
      m_offer->reason.clear();
      startProbe();
    }
    refresh();
  }

  void PreviewEditController::enable() {
    if (!m_offer || !m_offer->checked || !m_offer->reason.empty() || m_opening || m_session) {
      return;
    }
    m_opening = CancelToken{};
    waitForEditor();
    startEditableRead(
        m_offer->entry, *m_opening, m_shownEncoding, engineFor(m_offer->entry) ? EngineRead::Whole : EngineRead::None,
        [this, alive = std::weak_ptr<int>(m_alive), token = *m_opening](auto read) {
          if (!alive.expired() && !token.cancelled()) {
            opened(std::move(read));
          }
        }
    );
    refresh();
  }

  void PreviewEditController::opened(std::expected<EditableTable, std::string> table) {
    if (refusedOpening(table ? nullptr : &table.error())) {
      return;
    }
    const auto identity = table->identity;
    const auto place = table->place;
    auto session =
        std::make_unique<TableEditSession>(std::move(*table), [this](InputArea& area) { m_hooks.focus(area); });
    m_table = session.get();
    begin(std::move(session), identity, place, {});
  }

  void PreviewEditController::settle() {
    if (m_table != nullptr) {
      m_table->commitField();
    }
  }

  bool PreviewEditController::unsaved() {
    settle();
    return m_gate.editing() && (m_gate.dirty() || typedHere());
  }
} // namespace luciole
