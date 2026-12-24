#include "ui/workbench/column_preview_text_load.h"

#include "core/log.h"
#include "fs/background_job.h"
#include "fs/cancel_token.h"
#include "fs/gio_interop.h"
#include "imaging/text_charset.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/highlighter_delay.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/column_preview_content.h"
#include "ui/workbench/column_preview_view.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    // Colored lines: text of every kind, and the hex dump of bytes that are not text.
    class TextLoad final : public ColumnPreviewLoad {
    public:
      // `sniffed`: the file's type does not say text, so bytes that are not text send it back to the page's own
      // preview instead of showing them as hex.
      TextLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, TextTileService& service,
          std::function<void()> frameNeeded, bool sniffed
      )
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_sniffed(sniffed), m_entry(request.entry),
            m_charset(request.charset), m_charsetChosen(request.charsetChosen), m_delay(request.highlighterDelay) {
        auto tiles = std::make_unique<TextTileView>(service);
        m_tiles = tiles.get();
        m_tiles->setTextSize(request.textSize * request.scale);
        m_tiles->onFrameNeeded = [this] { needFrame(); };
        m_tiles->modifiers = request.modifiers;
        m_view.setContent(std::move(tiles));
        m_view.encodingRow().onChosen = [this](const std::string& charset) { choose(charset); };
        begin();
      }
      ~TextLoad() override {
        m_token.cancel();
        m_view.encodingRow().onChosen = {};
        m_view.encodingRow().setEncoding({});
        m_tiles->onFrameNeeded = {};
        m_tiles->modifiers = {};
        m_tiles->setShown(false);
      }
      TextLoad(const TextLoad&) = delete;
      TextLoad& operator=(const TextLoad&) = delete;
      TextLoad(TextLoad&&) = delete;
      TextLoad& operator=(TextLoad&&) = delete;

      void update() override { m_tiles->update(); }
      void setSize(float textSize, float scale) override { m_tiles->setTextSize(textSize * scale); }

    private:
      // Reads the file as the encoding chosen, or as the first its bytes suggest; a load in flight is given up.
      void begin() {
        ++m_generation;
        m_delay.cancel();
        m_token.cancel();
        m_token = CancelToken{};
        m_tiles->showLoading();
        startTextDocumentLoad(
            m_entry.location(),
            {.name = m_entry.name,
             .contentType = std::string_view(m_entry.contentType.value_or("")),
             .charset = m_charset},
            m_token, [this, alive = lifetime(), generation = m_generation](const TextDocument& document) {
              if (!alive.expired() && generation == m_generation && document.state != TextDocumentState::Cancelled) {
                shown(document);
              }
            }
        );
      }

      // The external highlighter colors a text of unknown language once the file has stayed the selection; without
      // colors it stays plain.
      void colorLater(const TextDocument& document) {
        m_delay.arm([this, document] {
          runJob<std::optional<TextDocument>>(
              m_token,
              [document, name = m_entry.name, token = m_token] {
                return highlighterColors(document, {.name = name}, gioCancellable(token));
              },
              [this, alive = lifetime(), generation = m_generation](JobResult<std::optional<TextDocument>> reply) {
                if (!alive.expired() && generation == m_generation && reply && *reply) {
                  if (!m_tiles->recolor(**reply)) {
                    logDebug("[preview] colors for another text than the one shown; the text stays plain");
                  }
                }
              }
          );
        });
      }

      void choose(const std::string& charset) {
        m_charset = charset;
        begin();
      }

      void shown(const TextDocument& document) {
        if (m_sniffed && document.state == TextDocumentState::NotText) {
          m_status = ColumnPreviewStatus::Still;
          needFrame();
          return;
        }
        m_tiles->show(document);
        if (document.unknownLanguage) {
          colorLater(document);
        }
        const bool text = document.state == TextDocumentState::Shown || document.state == TextDocumentState::Cut;
        m_facts.lines.reset();
        m_facts.encoding.clear();
        m_facts.charset.clear();
        if (document.state == TextDocumentState::Shown) {
          m_facts.lines = document.facts.lines; // a cut text counts only the part read
        }
        // A text names its encoding unless it is UTF-8; an encoding that cannot read the file is named whichever it is.
        if ((text && document.facts.charset != "UTF-8") || document.state == TextDocumentState::NotInEncoding) {
          m_facts.encoding = std::string(charsetLabel(document.facts.charset));
          m_facts.charset = document.facts.charset;
        }
        m_view.encodingRow().setEncoding({.candidates = document.facts.charsets, .chosen = document.facts.charset});
        // A choice is kept for the file only while it gives text.
        if (m_charsetChosen && !m_charset.empty()) {
          m_charsetChosen(text ? m_charset : std::string());
        }
        const bool refused =
            document.state == TextDocumentState::PrivateKey || document.state == TextDocumentState::Container;
        const bool words = text || document.state == TextDocumentState::NotText || refused;
        badge(textBadge(document));
        m_status = words ? ColumnPreviewStatus::Shown : ColumnPreviewStatus::Failed;
        m_showsText = text || refused;
        m_rawBytes = document.state == TextDocumentState::NotText && document.facts.bytes > 0;
        needFrame();
      }

      bool m_sniffed;
      DirectoryEntry m_entry;
      std::string m_charset; // the encoding asked for; empty for the first of those the bytes suggest
      std::function<void(const std::string&)> m_charsetChosen;
      std::uint64_t m_generation = 0; // a reply of an earlier read is dropped
      CancelToken m_token;
      TextTileView* m_tiles = nullptr;
      HighlighterDelay m_delay; // the start of the external highlighter
    };

  } // namespace

  std::unique_ptr<ColumnPreviewLoad> startTextLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, TextTileService& service,
      std::function<void()> frameNeeded, bool sniffed
  ) {
    return std::make_unique<TextLoad>(view, request, service, std::move(frameNeeded), sniffed);
  }
} // namespace luciole
