#include "ui/workbench/column_preview_look.h"

#include "core/log.h"
#include "formats/file_kind.h"
#include "fs/archive_container.h"
#include "fs/cancel_token.h"
#include "fs/file_metadata.h"
#include "fs/gio_ptr.h"
#include "fs/user_file_save.h"
#include "i18n/i18n.h"
#include "imaging/content_signature.h"
#include "imaging/own_picture_type.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/table_loader.h"
#include "ui/workbench/column_preview_notice.h"
#include "ui/workbench/column_preview_view.h"

#include <cstdint>
#include <expected>
#include <gio/gio.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    const Logger kLog("column-preview-look");

    constexpr std::string_view kNamedKey = "ui.column-preview-look.this-file-is-named-as-name-but-holds-actual";
    constexpr std::string_view kUnnamedKey = "ui.column-preview-look.this-file-holds-actual-which-its-name-does";

    // The kind that shows a format, for the kinds a look can reach; none for a format no loader here shows.
    std::optional<ColumnPreviewKind> kindFor(ContentClass format, bool playback) {
      switch (format) {
      case ContentClass::Picture:
        return ColumnPreviewKind::Picture;
      case ContentClass::AnimatedPicture:
        return ColumnPreviewKind::Animation;
      case ContentClass::Pdf:
        return ColumnPreviewKind::Pdf;
      case ContentClass::Video:
      case ContentClass::Audio:
        return playback ? std::optional(ColumnPreviewKind::Media) : std::nullopt;
      case ContentClass::Document:
        return ColumnPreviewKind::Document;
      case ContentClass::Spreadsheet:
        return ColumnPreviewKind::Table;
      case ContentClass::Archive:
        return ColumnPreviewKind::Archive;
      case ContentClass::Model:
        return ColumnPreviewKind::Mesh;
      case ContentClass::Font:
        return ColumnPreviewKind::Still; // the page's own preview draws fonts
      case ContentClass::Text:
        return ColumnPreviewKind::Text;
      }
      return std::nullopt;
    }

    // These loads go by the type they are given; the others read the bytes and never change their mind.
    bool goesByType(ColumnPreviewKind kind) {
      return kind == ColumnPreviewKind::Picture
          || kind == ColumnPreviewKind::Animation
          || kind == ColumnPreviewKind::Document
          || kind == ColumnPreviewKind::Table
          || kind == ColumnPreviewKind::Mesh;
    }

    // A text target is for the binary pictures, sound, video and PDF: a document, table, model or archive that fails
    // says why it fails, whatever its bytes read as.
    bool mayBecomeText(ColumnPreviewKind kind) {
      return kind == ColumnPreviewKind::Picture
          || kind == ColumnPreviewKind::Animation
          || kind == ColumnPreviewKind::Media
          || kind == ColumnPreviewKind::Pdf;
    }

    // An archive is a target only for a file whose name says nothing: the sentences of a named format are not
    // overridden by a ZIP that happens to hold it, and a container name (xapk, whl) the Archive-Like Files switch
    // left off stays closed.
    bool mayBecomeArchive(ColumnPreviewKind kind, const DirectoryEntry& entry) {
      return (kind == ColumnPreviewKind::Binary || kind == ColumnPreviewKind::Text)
          && !archiveContainerType(entry.location(), "");
    }

    // The reader of a model format the signatures name.
    MeshFormat meshReaderFor(std::string_view mime) {
      return mime == "model/gltf-binary" ? MeshFormat::Gltf : MeshFormat::Ply;
    }

    // Whether the type the file has and the format its bytes name are one format to the loader of `kind`: a Word
    // template and a Word document, a CSV and a TSV, or an animated PNG and a PNG are not a mismatch. A model is the
    // same when the name's reader is the signature's. A Sniffed file has no loader of its own for a type, so its type
    // is never the format.
    bool
    sameFormat(ColumnPreviewKind kind, std::string_view name, std::string_view type, const DetectedContent& found) {
      if (kind == ColumnPreviewKind::Sniffed) {
        return false;
      }
      if (type == found.mime
          || g_content_type_is_a(std::string(type).c_str(), std::string(found.mime).c_str()) != FALSE) {
        return true;
      }
      if (kind == ColumnPreviewKind::Document) {
        const auto named = documentFormat(name, type);
        return named && named == documentFormat({}, found.mime);
      }
      if (kind == ColumnPreviewKind::Table) {
        const auto named = tableSource(name, type);
        return named && named == tableSource({}, found.mime);
      }
      return kind == ColumnPreviewKind::Mesh
          && found.kind == ContentClass::Model
          && meshFormat(name) == meshReaderFor(found.mime);
    }

    // Whether the name alone gives no type: no glob of the system's database matches it, or one that only says
    // "binary data" (.bin, .dat). The listing reads the contents of such a file for its type. A name that is an
    // archive container's, or a format the fork knows by name (a sound, video or model such as .g722, .obu or .ply),
    // counts as saying something.
    bool nameSaysNothing(const DirectoryEntry& entry) {
      const GString guess(g_content_type_guess(entry.name.c_str(), nullptr, 0, nullptr));
      return (!guess || g_content_type_is_unknown(guess.get()) != FALSE)
          && !isBrowsableArchive(entry.location(), "")
          && formats::fileKind(entry.name).content == formats::ContentKind::Other
          && !modelFormat(entry.name);
    }

    // A ZIP type the listing read from the contents of a file whose name says nothing: a Word, Excel or OpenDocument
    // file is a ZIP to the system when its name does not say what it is. The Archive-Like Files switch is not asked:
    // it decides for the container names it lists, and the preview shows a document as a document under its own name
    // whatever it says.
    bool zipOfNoName(const ColumnPreviewRequest& request, bool nameless) {
      return request.kind == ColumnPreviewKind::Archive
          && request.entry.contentType.value_or("") == "application/zip"
          && nameless;
    }

    class LookLoad final : public ColumnPreviewLoad {
    public:
      LookLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, frameNeeded), m_request(request), m_nameless(nameSaysNothing(request.entry)),
            m_zipOfNoName(zipOfNoName(request, m_nameless)), m_workers(workers), m_frameNeeded(std::move(frameNeeded)) {
        m_view.setNote({});
        m_inner = startKindLoad(m_view, m_request, m_workers, innerFrameNeeded());
        if (!m_inner) {
          throw std::invalid_argument("a look needs a kind that has a load");
        }
        mirror();
      }
      ~LookLoad() override { m_token.cancel(); }
      LookLoad(const LookLoad&) = delete;
      LookLoad& operator=(const LookLoad&) = delete;
      LookLoad(LookLoad&&) = delete;
      LookLoad& operator=(LookLoad&&) = delete;

      void update() override {
        if (m_inner) {
          m_inner->update();
        }
        if (m_phase == Phase::Watching && m_inner && unread()) {
          m_phase = Phase::Reading;
          readHead();
        }
        mirror();
      }
      void setSize(float textSize, float scale) override {
        m_request.textSize = textSize;
        m_request.scale = scale;
        if (m_inner) {
          m_inner->setSize(textSize, scale);
        }
      }
      void setAudioVisual(const AudioVisualChoice& choice) override {
        m_request.audioVisual = choice;
        if (m_inner) {
          m_inner->setAudioVisual(choice);
        }
      }
      void setMediaLoop(bool loop) override {
        m_request.mediaLoop = loop;
        if (m_inner) {
          m_inner->setMediaLoop(loop);
        }
      }

    private:
      enum class Phase : std::uint8_t { Watching, Reading, Done };

      // The load of the name could not read the file as its format, or it read it as what the name does not say.
      bool unread() const {
        return m_inner->status() == ColumnPreviewStatus::Failed
            || m_inner->showsRawBytes()
            || (m_request.kind == ColumnPreviewKind::Sniffed && m_inner->status() == ColumnPreviewStatus::Still)
            || m_zipOfNoName;
      }

      void readHead() {
        startUserFileRead(
            m_request.entry.location(), kContentHeadBytes, m_token,
            [this, alive = lifetime()](std::expected<UserFileContent, FileError> read) {
              if (alive.expired() || (!read && read.error().kind == FileErrorKind::Cancelled)) {
                return;
              }
              m_phase = Phase::Done;
              if (read) {
                look(read->bytes);
              } else {
                // The load of the name has said what it could; a file whose head cannot be read keeps that.
                kLog.debug(
                    "the first bytes of a {} file could not be read: {}", m_request.entry.contentType.value_or(""),
                    read.error().message
                );
              }
              mirror();
              needFrame();
            }
        );
      }

      void look(const std::string& head) {
        const auto found = detectContent(head);
        if (!found) {
          return;
        }
        const std::string type(m_request.entry.contentType.value_or(""));
        const auto kind = kindFor(found->kind, m_request.playback);
        if (!kind || sameFormat(m_request.kind, m_request.entry.name, type, *found)) {
          return;
        }
        // The bytes carry the signature of a format the name says and this build cannot show: its notice stands.
        if (namedFormatNeedsHead(m_request.entry.name) && namedFormatNotice(m_request.entry.name, head)) {
          return;
        }
        if ((*kind == ColumnPreviewKind::Text && !mayBecomeText(m_request.kind))
            || (*kind == ColumnPreviewKind::Archive && !mayBecomeArchive(m_request.kind, m_request.entry))) {
          return;
        }
        if (*kind == m_request.kind && !goesByType(*kind)) {
          return; // the loader reads the bytes itself: another try would read the same
        }
        switchTo(*kind, *found, type);
      }

      void switchTo(ColumnPreviewKind kind, const DetectedContent& found, const std::string& type) {
        const std::string actual = i18n::tr(found.phraseKey);
        // The name's own type is the detected one (a PAM, FITS or MIFF file the system calls text, say): the picture's
        // kind, and no note, since the name says nothing else.
        const auto named = namedOwnPictureType(m_request.entry.name);
        const bool nameSaysIt = named && *named == found.mime;
        if (nameSaysIt) {
          m_view.setKind(fileTypeDescription(FileType::Regular, false, InternedText(found.mime)));
        }
        m_view.setNote(
            nameSaysIt ? std::string{}
                : unknownContentType(type) || m_nameless
                ? i18n::tr(kUnnamedKey, "actual", actual)
                : i18n::tr(
                      kNamedKey, "named", fileTypeDescription(FileType::Regular, false, m_request.entry.contentType),
                      "actual", actual
                  )
        );
        m_request.kind = kind;
        m_request.fallback = ColumnPreviewKind::Still;
        m_request.entry.contentType = InternedText(found.mime);
        m_request.meshAs = kind == ColumnPreviewKind::Mesh ? std::optional(meshReaderFor(found.mime)) : std::nullopt;
        m_inner.reset();
        m_switched = true;
        if (kind == ColumnPreviewKind::Still) {
          m_facts = {};
          m_stillEntry = m_request.entry;
          m_status = ColumnPreviewStatus::Still;
          return;
        }
        try {
          m_inner = startKindLoad(m_view, m_request, m_workers, innerFrameNeeded());
        } catch (const std::invalid_argument&) {
          fail(
              i18n::tr("ui.column-preview-link.this-file-could-not-be-previewed"),
              i18n::tr("thumbnails.preview-service.read-error")
          );
        }
      }

      // What the inner load asks the owner for, after this load has taken its facts and status: they are read at once,
      // not only when the next frame calls update().
      std::function<void()> innerFrameNeeded() {
        return [this] {
          mirror();
          if (m_frameNeeded) {
            m_frameNeeded();
          }
        };
      }

      void mirror() {
        if (!m_inner) {
          return;
        }
        m_status = m_phase == Phase::Reading ? ColumnPreviewStatus::Loading : m_inner->status();
        m_facts = m_inner->facts();
        m_stillEntry = m_inner->stillEntry();
        m_showsText = m_inner->showsText();
        m_showsTable = m_inner->showsTable() && !m_switched;
      }

      ColumnPreviewRequest m_request;
      // Asked once: the name and the first type do not change while the look lives.
      const bool m_nameless;
      const bool m_zipOfNoName;
      WorkbenchPreviewWorkers m_workers;
      std::function<void()> m_frameNeeded;
      CancelToken m_token;
      std::unique_ptr<ColumnPreviewLoad> m_inner;
      Phase m_phase = Phase::Watching;
      bool m_switched = false;
    };
  } // namespace

  bool takesLook(ColumnPreviewKind kind) {
    switch (kind) {
    case ColumnPreviewKind::Picture:
    case ColumnPreviewKind::Animation:
    case ColumnPreviewKind::Media:
    case ColumnPreviewKind::Pdf:
    case ColumnPreviewKind::Table:
    case ColumnPreviewKind::Document:
    case ColumnPreviewKind::Archive:
    case ColumnPreviewKind::Mesh:
    case ColumnPreviewKind::Text:
    case ColumnPreviewKind::Binary:
    case ColumnPreviewKind::Sniffed:
      return true;
    case ColumnPreviewKind::Still:
    case ColumnPreviewKind::Notice:
    case ColumnPreviewKind::Link:
      return false;
    }
    return false;
  }

  std::unique_ptr<ColumnPreviewLoad> startLookLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<LookLoad>(view, request, workers, std::move(frameNeeded));
  }
} // namespace luciole
