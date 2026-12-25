#include "app/page/editor_formatting.h"

#include "app/page/formatter_program.h"
#include "app/page/preview_edit_engine.h"
#include "fs/background_job.h"
#include "i18n/i18n.h"

#include <expected>
#include <string_view>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF"; // stays with the document, and no program needs it
  } // namespace

  EditorFormatting::EditorFormatting(incant::EditedText& text, std::filesystem::path file)
      : m_text(text), m_file(std::move(file)) {}

  EditorFormatting::~EditorFormatting() { m_token.cancel(); }

  void EditorFormatting::setFormatters(const TextFormatters& formatters) {
    const auto* const found = m_text.offers(incant::request::kReplaceAll)
        ? textFormatterFor(formatters, m_file.filename().native())
        : nullptr;
    m_formatter = found != nullptr ? std::optional(*found) : std::nullopt;
  }

  bool EditorFormatting::available() const { return !m_text.closed() && (m_formatter || m_text.formats()); }

  void EditorFormatting::format(std::function<void(const std::string& reason)> failed) {
    if (m_running || !available()) {
      return;
    }
    if (!m_formatter) {
      m_text.edit(incant::request::format());
      return;
    }
    m_running = true;
    m_text.copy([this, alive = std::weak_ptr<int>(m_alive), revision = m_text.revision(),
                 failed =
                     std::move(failed)](std::expected<std::string, incant::EditedText::ContentError> bytes) mutable {
      if (alive.expired()) {
        return;
      }
      m_running = false;
      if (bytes && m_formatter) {
        run(std::move(*bytes), revision, [failed = std::move(failed)](const std::optional<std::string>& failure) {
          if (failure) {
            failed(i18n::tr("editing.format.unchanged", "reason", *failure));
          }
        });
      }
    });
  }

  void EditorFormatting::formatForSave(std::string bytes, std::uint64_t revision, Done done) {
    run(std::move(bytes), revision, std::move(done));
  }

  void EditorFormatting::run(std::string bytes, std::uint64_t revision, Done done) {
    m_token.cancel(); // a save comes before what was begun
    m_token = CancelToken{};
    m_running = true;
    using Reply = std::expected<std::string, std::string>;
    runJob<Reply>(
        m_token,
        [command = m_formatter->command, file = m_file, bytes = std::move(bytes), token = m_token] {
          std::string_view text = bytes;
          if (text.starts_with(kByteOrderMark)) {
            text.remove_prefix(kByteOrderMark.size());
          }
          auto out = runFormatter(command, file, text, {.output = kEngineByteLimit, .time = kPatience}, token);
          if (out && out->starts_with(kByteOrderMark)) {
            out->erase(0, kByteOrderMark.size());
          }
          return out;
        },
        [this, alive = std::weak_ptr<int>(m_alive), token = m_token, revision, program = m_formatter->command.front(),
         done = std::move(done)](JobResult<Reply> reply) mutable {
          if (alive.expired() || token.cancelled()) {
            return;
          }
          m_running = false;
          if (!reply || !*reply) {
            done(reply ? std::move(reply->error()) : std::move(reply.error().message));
          } else if (m_text.closed() || m_text.revision() != revision) {
            done(i18n::tr("editing.format.text-changed", "program", program));
          } else {
            m_text.edit(incant::request::replaceAll(**reply));
            done(std::nullopt);
          }
        }
    );
  }
} // namespace luciole
