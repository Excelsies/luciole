#include "app/page/preview_edit_controller.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_text.h"
#include "core/log.h"
#include "editing/text_buffer.h"
#include "i18n/i18n.h"
#include "imaging/text_encoding.h"
#include "incant/engine_path.h"
#include "thumbnails/table_loader.h"

#include <memory>
#include <string>
#include <utility>

// The controller's choice between the two text editors, and the start of an edit through the text engine.
namespace luciole {
  namespace {
    constexpr Logger kLog("text-engine");
    static_assert(kEngineByteLimit >= editing::kEditByteLimit); // no file is too large for the engine only
  } // namespace

  void PreviewEditController::setUsesEngine(bool uses) {
    if (uses == m_usesEngine) {
      return;
    }
    m_usesEngine = uses;
    m_engineGivenUp = false;
    m_passedOver.reset();
    m_engineMissing.clear();
    // The two editors take files of different sizes, so the file is judged anew; one that is edited stays as it is.
    if (m_offer && !m_session) {
      const auto entry = m_offer->entry;
      offer(nullptr);
      offer(&entry);
    }
  }

  void PreviewEditController::setMarksChanges(bool marks) {
    m_marksChanges = marks;
    if (auto* const session = dynamic_cast<EngineEditSession*>(m_session.get())) {
      session->markChanges(marks ? m_file : std::nullopt);
    }
  }

  void PreviewEditController::setCompletesWhileTyping(bool completes) {
    m_completesWhileTyping = completes;
    if (auto* const session = dynamic_cast<EngineEditSession*>(m_session.get())) {
      session->completeWhileTyping(completes);
    }
  }

  void PreviewEditController::setFormatters(const TextFormatters& formatters) {
    if (formatters == m_formatters) {
      return;
    }
    m_formatters = formatters;
    if (auto* const session = dynamic_cast<EngineEditSession*>(m_session.get())) {
      session->setFormatters(m_formatters);
    }
  }

  void PreviewEditController::setWraps(bool prose, bool code) {
    m_wrapsProse = prose;
    m_wrapsCode = code;
    if (auto* const session = dynamic_cast<EngineEditSession*>(m_session.get())) {
      session->setWraps(prose, code);
    }
  }

  void PreviewEditController::chooseWrap(bool prose, bool on) {
    setWraps(prose ? on : m_wrapsProse, prose ? m_wrapsCode : on);
    m_hooks.wrapChosen(prose, on);
  }

  std::vector<EditorCommand> PreviewEditController::moreCommands() {
    if (!m_hooks.scripts || !m_file) {
      return {};
    }
    // A script gets the file, which does not have the unsaved changes.
    return {{
        .label = i18n::tr("actions.scripts.label"),
        .shortcut = std::nullopt,
        .enabled = !m_session->modified() && (!m_hooks.listed || m_hooks.listed(*m_file)),
        .run = {},
        .glyph = "script",
        .submenu = [this, alive = std::weak_ptr<int>(m_alive), file = *m_file](std::size_t row, int id) {
          if (!alive.expired() && m_file == file && !m_session->modified()) {
            m_hooks.scripts(file, row, id);
          }
        },
    }};
  }

  std::optional<std::filesystem::path> PreviewEditController::engineFor(const DirectoryEntry& entry) {
    // The engine takes UTF-8 only.
    const bool utf8 = m_shownEncoding.empty() || textEncodingOfCharset(m_shownEncoding) == TextEncoding::Utf8;
    const bool passedOver = m_passedOver && m_passedOver->file == entry.location();
    if (!m_usesEngine
        || m_engineGivenUp
        || passedOver
        || !utf8
        || tableSource(entry.name, entry.contentType.value_or(""))) {
      return std::nullopt;
    }
    auto program = incant::findEngine(incant::EnginePlaces::fromProcess());
    if (program) {
      return std::move(*program);
    }
    if (m_engineMissing != program.error()) {
      m_engineMissing = program.error();
      kLog.warn("text files open in the built-in editor: {}", m_engineMissing);
    }
    return std::nullopt;
  }

  std::string PreviewEditController::tooLarge(const DirectoryEntry& entry) {
    const bool engine = engineFor(entry).has_value();
    if (!entry.size || *entry.size <= (engine ? kEngineByteLimit : editing::kEditByteLimit)) {
      return {};
    }
    return i18n::tr(engine ? kTooLargeForEngineKey : kTooLargeToEditKey);
  }

  void PreviewEditController::giveUpEngine(const std::string& reason) {
    m_engineGivenUp = true; // until the setting is turned on again
    kLog.warn("text files open in the built-in editor: {}", reason);
    enableBuiltIn();
  }

  void PreviewEditController::passOver(const std::string& reason) {
    if (m_offer) {
      kLog.warn("{} opens in the built-in editor: {}", m_offer->entry.displayName(), reason);
      m_passedOver = PassedOver{
          .file = m_offer->entry.location(), .notice = i18n::tr("editing.engine.passed-over", "reason", reason)
      };
    }
    enableBuiltIn();
    if (m_offer && !m_offer->reason.empty()) { // too large for that editor
      m_offer->reason = i18n::tr("editing.engine.passed-over-large", "reason", reason);
      refresh();
    }
  }

  void PreviewEditController::enableBuiltIn() {
    m_opening.reset();
    if (!m_offer) {
      return;
    }
    m_offer->reason = tooLarge(m_offer->entry);
    enable();
    refresh();
    m_hooks.frameNeeded();
  }

  void PreviewEditController::opened(std::expected<EngineFile, std::string> file) {
    if (!file) {
      (void)refusedOpening(&file.error());
      return;
    }
    const auto program = m_offer ? engineFor(m_offer->entry) : std::nullopt;
    if (!program) {
      giveUpEngine(m_engineMissing);
      return;
    }
    auto engine = incant::Engine::shared(*program);
    if (!engine) {
      giveUpEngine(engine.error());
      return;
    }
    // The controller keeps the session while the engine takes the file; another offer drops both.
    m_engineOpening = std::make_unique<EngineEditSession>(
        std::move(*engine), m_copyInterval.value_or(EngineEditSession::kCopyInterval)
    );
    m_engineOpening->open(
        m_offer->entry.name, std::move(file->bytes),
        [this, identity = file->identity, place = std::move(file->place),
         mode = file->mode](std::expected<void, EngineEditSession::Refusal> result) {
          auto session = std::move(m_engineOpening);
          if (!m_opening || m_opening->cancelled()) {
            return;
          }
          if (!result) {
            const auto& refusal = result.error();
            refusal.ofThisFile ? passOver(refusal.reason) : giveUpEngine(refusal.reason);
          } else if (!refusedOpening(nullptr)) {
            m_fileMode = mode;
            session->setWraps(m_wrapsProse, m_wrapsCode); // before there is a view
            begin(std::move(session), identity, place, {});
            if (const auto path = m_file->nativePath()) {
              auto& edited = static_cast<EngineEditSession&>(*m_session);
              edited.followStyle(*path);
              edited.formatWith(*path, m_formatters);
            }
            setMarksChanges(m_marksChanges);
            setCompletesWhileTyping(m_completesWhileTyping);
          }
        }
    );
  }
} // namespace luciole
