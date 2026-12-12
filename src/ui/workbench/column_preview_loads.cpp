#include "ui/workbench/column_preview_loads.h"

#include "fs/background_job.h"
#include "fs/cancel_token.h"
#include "fs/gio_interop.h"
#include "i18n/i18n.h"
#include "imaging/text_charset.h"
#include "imaging/text_document_loader.h"
#include "operations/archive_service.h"
#include "thumbnails/document_loader.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/table_loader.h"
#include "thumbnails/thumbnail_service.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/workbench/column_preview_card.h"
#include "ui/workbench/column_preview_link.h"
#include "ui/workbench/column_preview_look.h"
#include "ui/workbench/column_preview_media.h"
#include "ui/workbench/column_preview_mesh.h"
#include "ui/workbench/column_preview_notice.h"
#include "ui/workbench/column_preview_pdf.h"
#include "ui/workbench/column_preview_picture.h"
#include "ui/workbench/column_preview_view.h"

#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kLoadingKey = "view.placeholder.loading";
    constexpr std::string_view kArchiveUnreadableKey = "preview.archive.read-failed";
    constexpr std::string_view kReadErrorKey = "preview.status.read-error";
    constexpr std::string_view kNoTextKey = "preview.document.no-text";

    // Bounds of a preview, which loads on its own as the cursor rests on a file; extraction has none.
    constexpr ArchiveLimits kArchiveLimits{
        .maxArchiveBytes = 4ULL * 1024 * 1024 * 1024,
        .maxExpandedBytes = 8ULL * 1024 * 1024 * 1024,
        .maxEntries = 50000,
        .maxMetadataBytes = 16U * 1024 * 1024,
        .maxDepth = 128,
        .maxTime = std::chrono::seconds(15),
    };

    std::string contentTypeOf(const DirectoryEntry& entry) { return std::string(entry.contentType.value_or("")); }

    struct ArchiveListing {
      formats::TableGrid grid;
      std::size_t members = 0;
    };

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
            m_charset(request.charset), m_charsetChosen(request.charsetChosen) {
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
        m_token.cancel();
        m_token = CancelToken{};
        m_tiles->showLoading();
        startTextDocumentLoad(
            m_entry.location(), {.name = m_entry.name, .contentType = contentTypeOf(m_entry), .charset = m_charset},
            m_token, [this, alive = lifetime(), generation = m_generation](const TextDocument& document) {
              if (!alive.expired() && generation == m_generation && document.state != TextDocumentState::Cancelled) {
                shown(document);
              }
            }
        );
      }

      // The external highlighter colors a text of unknown language after it shows; without colors it stays plain.
      void colorLater(const TextDocument& document) {
        runJob<std::optional<TextDocument>>(
            m_token,
            [document, name = m_entry.name, token = m_token] {
              return highlighterColors(document, {.name = name}, gioCancellable(token));
            },
            [this, alive = lifetime(), generation = m_generation](JobResult<std::optional<TextDocument>> reply) {
              if (!alive.expired() && generation == m_generation && reply && *reply) {
                m_tiles->recolor(**reply);
              }
            }
        );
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
    };

    // The text of a Word or OpenDocument file, read in the helper and drawn on the page card as read-only text.
    class DocumentLoad final : public ColumnPreviewLoad {
    public:
      DocumentLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, TextTileService& service,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_service(service),
            m_textSize(request.textSize * request.scale), m_modifiers(request.modifiers) {
        m_view.showMessage(i18n::tr(kLoadingKey));
        startDocumentLoad(
            {.location = request.entry.location(),
             .name = request.entry.name,
             .contentType = contentTypeOf(request.entry)},
            m_token, [this, alive = lifetime()](DocumentResult result) {
              if (!alive.expired()) {
                arrived(std::move(result));
              }
            }
        );
      }
      ~DocumentLoad() override {
        m_token.cancel();
        if (m_tiles != nullptr) {
          m_tiles->onFrameNeeded = {};
          m_tiles->modifiers = {};
          m_tiles->setShown(false);
        }
      }
      DocumentLoad(const DocumentLoad&) = delete;
      DocumentLoad& operator=(const DocumentLoad&) = delete;
      DocumentLoad(DocumentLoad&&) = delete;
      DocumentLoad& operator=(DocumentLoad&&) = delete;

      void update() override {
        if (m_tiles != nullptr) {
          m_tiles->update();
        }
      }
      void setSize(float textSize, float scale) override {
        m_textSize = textSize * scale;
        if (m_tiles != nullptr) {
          m_tiles->setTextSize(m_textSize);
        }
      }

    private:
      void arrived(DocumentResult result) {
        if (!result) {
          if (result.error() != DocumentFailure::Cancelled) {
            fail(std::string(documentFailureMessage(result.error())), documentFailureBadge(result.error()));
            needFrame();
          }
          return;
        }
        const auto& document = **result;
        if (document.blocks.empty()) {
          m_view.showMessage(i18n::tr(kNoTextKey));
        } else {
          auto tiles = std::make_unique<TextTileView>(m_service);
          m_tiles = tiles.get();
          m_tiles->setTextSize(m_textSize);
          m_tiles->onFrameNeeded = [this] { needFrame(); };
          m_tiles->modifiers = m_modifiers;
          TextDocument shown;
          shown.state = document.truncated() ? TextDocumentState::Cut : TextDocumentState::Shown;
          shown.document = *result;
          shown.facts.bytes = documentTextBytes(document);
          m_tiles->show(shown);
          m_view.setContent(std::move(tiles));
        }
        badge(documentBadge(document));
        m_status = ColumnPreviewStatus::Shown;
        needFrame();
      }

      TextTileService& m_service;
      CancelToken m_token;
      TextTileView* m_tiles = nullptr;
      float m_textSize;
      std::function<std::uint32_t()> m_modifiers;
    };

    // The table view over a TableGrid; the owner fills it.
    class GridLoad : public ColumnPreviewLoad {
    public:
      ~GridLoad() override {
        if (m_table != nullptr) {
          m_table->onFrameNeeded = {};
          m_table->onSheetChosen = {};
        }
      }
      GridLoad(const GridLoad&) = delete;
      GridLoad& operator=(const GridLoad&) = delete;
      GridLoad(GridLoad&&) = delete;
      GridLoad& operator=(GridLoad&&) = delete;

      void update() override {
        if (m_table != nullptr) {
          m_table->update();
        }
      }
      void setSize(float textSize, float scale) override {
        m_textSize = textSize * scale;
        if (m_table != nullptr) {
          m_table->setTextSize(m_textSize);
        }
      }

    protected:
      GridLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded)
          : ColumnPreviewLoad(view, std::move(frameNeeded)), m_textSize(request.textSize * request.scale) {
        m_view.showMessage(i18n::tr(kLoadingKey));
      }

      TableView& table() {
        if (m_table == nullptr) {
          auto made = std::make_unique<TableView>();
          m_table = made.get();
          m_table->setTextSize(m_textSize);
          m_table->onFrameNeeded = [this] { needFrame(); };
          m_view.setContent(std::move(made));
        }
        return *m_table;
      }
      bool hasTable() const noexcept { return m_table != nullptr; }

    private:
      TableView* m_table = nullptr;
      float m_textSize;
    };

    // CSV, TSV, XLSX and ODS; a workbook reloads the sheet picked in its sheet list.
    class TableLoad final : public GridLoad {
    public:
      TableLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded)
          : GridLoad(view, request, std::move(frameNeeded)), m_request{
                                                                 .location = request.entry.location(),
                                                                 .name = request.entry.name,
                                                                 .contentType = contentTypeOf(request.entry),
                                                                 .sheetIndex = 0
                                                             } {
        load(0);
      }
      ~TableLoad() override { m_token.cancel(); }
      TableLoad(const TableLoad&) = delete;
      TableLoad& operator=(const TableLoad&) = delete;
      TableLoad(TableLoad&&) = delete;
      TableLoad& operator=(TableLoad&&) = delete;

    private:
      void load(std::size_t sheet) {
        m_token.cancel();
        m_token = CancelToken{};
        m_request.sheetIndex = sheet;
        startTableLoad(m_request, m_token, [this, alive = lifetime(), token = m_token](TableResult result) {
          if (!alive.expired() && !token.cancelled()) {
            arrived(std::move(result));
          }
        });
      }

      void arrived(TableResult result) {
        if (result && *result) {
          auto& view = table();
          view.onSheetChosen = [this](std::size_t sheet) { load(sheet); };
          if (!(*result)->rowsCut) {
            m_facts.cells = std::pair((*result)->rowCount, (*result)->columnCount); // a cut grid counts its own rows
          } else {
            m_facts.cells.reset();
          }
          badge(tableBadge(**result));
          view.setTable(std::move(*result));
          m_status = ColumnPreviewStatus::Shown;
          m_showsTable = true;
        } else if (hasTable()) {
          table().setMessage(result ? i18n::tr("preview.table.read-failed") : result.error());
          badge(i18n::tr(kReadErrorKey));
        } else {
          fail(result ? i18n::tr("preview.table.read-failed") : result.error(), i18n::tr(kReadErrorKey));
        }
        needFrame();
      }

      TableRequest m_request;
      CancelToken m_token;
    };

    // The archive's catalog as a table of its entries.
    class ArchiveLoad final : public GridLoad {
    public:
      ArchiveLoad(ColumnPreviewView& view, const ColumnPreviewRequest& request, std::function<void()> frameNeeded)
          : GridLoad(view, request, std::move(frameNeeded)),
            m_service(std::make_unique<ArchiveService>(kArchiveLimits)) {
        m_service->setChangedCallback([this] {
          m_changed = true;
          needFrame();
        });
        if (!m_service->inspect(request.entry.location())) {
          m_service.reset();
          fail(i18n::tr(kArchiveUnreadableKey), i18n::tr(kReadErrorKey));
        }
      }
      ~ArchiveLoad() override { m_token.cancel(); }
      ArchiveLoad(const ArchiveLoad&) = delete;
      ArchiveLoad& operator=(const ArchiveLoad&) = delete;
      ArchiveLoad(ArchiveLoad&&) = delete;
      ArchiveLoad& operator=(ArchiveLoad&&) = delete;

      void update() override {
        if (m_service && std::exchange(m_changed, false)) {
          read();
        }
        GridLoad::update();
      }

    private:
      // The service is let go here, never inside its own callback.
      void read() {
        if (m_service->phase() == ArchivePhase::WaitingPassword) {
          m_service.reset();
          fail(i18n::tr("preview.archive.password-protected"), i18n::tr("preview.badge.password-needed"));
          return;
        }
        if (m_service->busy()) {
          return;
        }
        auto catalog = m_service->catalog();
        const auto error = m_service->error();
        m_service.reset();
        if (!catalog) {
          fail(
              error ? archiveRefusal(*error) : i18n::tr(kArchiveUnreadableKey),
              error ? archiveBadge(*error) : i18n::tr(kReadErrorKey)
          );
          return;
        }
        runJob<ArchiveListing>(
            m_token, [catalog] { return ArchiveListing{archiveGrid(*catalog), archiveMemberCount(*catalog)}; },
            [this, alive = lifetime()](JobResult<ArchiveListing> listing) {
              if (alive.expired()) {
                return;
              }
              if (!listing) {
                fail(i18n::tr(kArchiveUnreadableKey), i18n::tr(kReadErrorKey));
              } else {
                m_facts.entries = listing->members;
                badge(listing->members == 0 ? i18n::tr("preview.status.empty") : "");
                table().setTable(std::make_shared<const formats::TableGrid>(std::move(listing->grid)));
                m_status = ColumnPreviewStatus::Shown;
              }
              needFrame();
            }
        );
      }

      std::unique_ptr<ArchiveService> m_service;
      CancelToken m_token;
      bool m_changed = false;
    };
  } // namespace

  ColumnPreviewLoad::ColumnPreviewLoad(ColumnPreviewView& view, std::function<void()> frameNeeded)
      : m_view(view), m_frameNeeded(std::move(frameNeeded)) {}

  ColumnPreviewLoad::~ColumnPreviewLoad() {
    m_view.setContent(nullptr);
    m_view.setStatus({}, false);
  }

  void ColumnPreviewLoad::fail(std::string message, std::string_view label) {
    m_view.showMessage(std::move(message));
    badge(label);
    m_status = ColumnPreviewStatus::Failed;
  }

  void ColumnPreviewLoad::badge(std::string_view label) { m_view.setStatus(label, isProblemBadge(label)); }

  void ColumnPreviewLoad::needFrame() const {
    if (m_frameNeeded) {
      m_frameNeeded();
    }
  }

  std::unique_ptr<ColumnPreviewLoad> startColumnPreviewLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    return takesLook(request.kind) ? startLookLoad(view, request, workers, std::move(frameNeeded))
                                   : startKindLoad(view, request, workers, std::move(frameNeeded));
  }

  std::unique_ptr<ColumnPreviewLoad> startKindLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    switch (request.kind) {
    case ColumnPreviewKind::Text:
    case ColumnPreviewKind::Binary:
    case ColumnPreviewKind::Sniffed:
      if (workers.text == nullptr) {
        throw std::invalid_argument("a text preview needs the text tile service");
      }
      return std::make_unique<TextLoad>(
          view, request, *workers.text, std::move(frameNeeded), request.kind == ColumnPreviewKind::Sniffed
      );
    case ColumnPreviewKind::Notice:
      return startNoticeLoad(view, request, workers, std::move(frameNeeded));
    case ColumnPreviewKind::Document:
      if (workers.text == nullptr) {
        throw std::invalid_argument("a document preview needs the text tile service");
      }
      return std::make_unique<DocumentLoad>(view, request, *workers.text, std::move(frameNeeded));
    case ColumnPreviewKind::Table:
      return std::make_unique<TableLoad>(view, request, std::move(frameNeeded));
    case ColumnPreviewKind::Archive:
      return std::make_unique<ArchiveLoad>(view, request, std::move(frameNeeded));
    case ColumnPreviewKind::Mesh:
      return startMeshLoad(view, request, std::move(frameNeeded));
    case ColumnPreviewKind::Animation:
    case ColumnPreviewKind::Picture:
      return startPictureLoad(view, request, workers.thumbnails, std::move(frameNeeded));
    case ColumnPreviewKind::Media:
      return startMediaLoad(view, request, workers.thumbnails, std::move(frameNeeded));
    case ColumnPreviewKind::Pdf:
      return startPdfLoad(view, request, workers.thumbnails, std::move(frameNeeded));
    case ColumnPreviewKind::Link:
      return startLinkLoad(view, request, workers, std::move(frameNeeded));
    case ColumnPreviewKind::Still:
      return nullptr;
    }
    return nullptr;
  }
} // namespace luciole
