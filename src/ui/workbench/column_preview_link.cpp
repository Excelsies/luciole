#include "ui/workbench/column_preview_link.h"

#include "fs/background_job.h"
#include "fs/cancel_token.h"
#include "fs/file_metadata.h"
#include "fs/link_resolve.h"
#include "i18n/i18n.h"
#include "ui/workbench/column_preview_view.h"

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace luciole {
  namespace {
    constexpr std::string_view kLoadingKey = "ui.miller-view.loading";
    constexpr std::string_view kMissingKey = "ui.column-preview-link.target-of-this-link-is-missing";
    constexpr std::string_view kLoopKey = "ui.column-preview-link.link-points-back-to-itself";
    constexpr std::string_view kUnreachableKey = "ui.column-preview-link.target-of-this-link-could-not-be-reached";
    constexpr std::string_view kChangedKey = "ui.column-preview-link.links-target-changed-while-it-was-read";
    constexpr std::string_view kReadErrorKey = "thumbnails.preview-service.read-error";

    class LinkLoad final : public ColumnPreviewLoad {
    public:
      LinkLoad(
          ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
          std::function<void()> frameNeeded
      )
          : ColumnPreviewLoad(view, frameNeeded), m_request(request), m_workers(workers),
            m_frameNeeded(std::move(frameNeeded)), m_textSize(request.textSize), m_scale(request.scale) {
        m_view.showMessage(i18n::tr(kLoadingKey));
        runJob<ResolvedLink>(
            m_token, [link = request.entry.location(), token = m_token] { return resolveLink(link, token); },
            [this, alive = lifetime()](JobResult<ResolvedLink> resolved) {
              if (!alive.expired()) {
                arrived(std::move(resolved));
              }
            }
        );
      }
      ~LinkLoad() override { m_token.cancel(); }
      LinkLoad(const LinkLoad&) = delete;
      LinkLoad& operator=(const LinkLoad&) = delete;
      LinkLoad(LinkLoad&&) = delete;
      LinkLoad& operator=(LinkLoad&&) = delete;

      void update() override {
        if (!m_inner) {
          return;
        }
        m_inner->update();
        if (m_verified) {
          mirror();
        } else if (!m_verifying && m_inner->status() != ColumnPreviewStatus::Loading) {
          verify();
        }
      }
      void setSize(float textSize, float scale) override {
        m_textSize = textSize;
        m_scale = scale;
        if (m_inner) {
          m_inner->setSize(textSize, scale);
        }
      }
      void setAudioVisual(const AudioVisualChoice& choice) override {
        m_request.audioVisual = choice; // for the inner load, if it has not started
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
      void arrived(JobResult<ResolvedLink> resolved) {
        if (!resolved) {
          if (resolved.error().kind != FileErrorKind::Cancelled) {
            ended(i18n::tr(kUnreachableKey));
          }
          return;
        }
        switch (resolved->end) {
        case LinkEnd::File:
          m_resolved = std::move(*resolved);
          start();
          return;
        case LinkEnd::NotFile:
          m_status = ColumnPreviewStatus::Still;
          break;
        case LinkEnd::Missing:
          ended(i18n::tr(kMissingKey));
          return;
        case LinkEnd::Loop:
          ended(i18n::tr(kLoopKey));
          return;
        case LinkEnd::Unreachable:
          ended(i18n::tr(kUnreachableKey));
          return;
        }
        needFrame();
      }

      // No file to show: the page's own card, with the sentence under the kind.
      void ended(std::string_view sentence) {
        m_view.setLink(sentence);
        m_status = ColumnPreviewStatus::Still;
        needFrame();
      }

      void start() {
        const auto& target = m_resolved.target;
        m_view.setLink(target.location().nativePath().value_or(target.name));
        m_facts.bytes = target.size;
        m_facts.modified = target.modifiedSeconds;
        const auto name = target.location();
        const auto type = std::string(target.contentType.value_or(""));
        auto request = m_request;
        request.entry = target;
        request.linkedFrom = m_request.entry.location();
        request.textSize = m_textSize;
        request.scale = m_scale;
        request.kind = columnPreviewKind(name, type, true, m_request.playback, m_request.openAsArchive);
        request.fallback =
            columnPreviewKindWithoutNotice(name, type, true, m_request.playback, m_request.openAsArchive);
        m_view.setKind(fileTypeDescription(FileType::Regular, false, target.contentType));
        if (request.kind == ColumnPreviewKind::Still) {
          verify(); // the page's own preview shows the target's card, once it is the file resolved
          return;
        }
        try {
          m_inner = startColumnPreviewLoad(m_view, request, m_workers, m_frameNeeded);
        } catch (const std::invalid_argument&) {
          fail(i18n::tr("ui.column-preview-link.this-file-could-not-be-previewed"), i18n::tr(kReadErrorKey));
        }
        needFrame();
      }

      // Once the inner load's status has left Loading, compares the target's path with the stamp taken at resolution,
      // on a worker. The content is drawn by then, and a difference replaces it with a sentence; the stamp is of the
      // path, not of the file the inner load opened, whose reads are the checked ones a directly selected file gets. A
      // card gets the target's entry only after the comparison.
      void verify() {
        m_verifying = true;
        runJob<bool>(
            m_token, [resolved = m_resolved] { return linkTargetUnchanged(resolved); },
            [this, alive = lifetime()](JobResult<bool> same) {
              if (alive.expired() || (!same && same.error().kind == FileErrorKind::Cancelled)) {
                return;
              }
              if (same && *same) {
                m_verified = true;
                if (!m_inner) {
                  m_stillEntry = m_resolved.target;
                  m_status = ColumnPreviewStatus::Still;
                }
              } else {
                m_inner.reset();
                fail(i18n::tr(kChangedKey), i18n::tr("thumbnails.preview-service.file-changed"));
              }
              needFrame();
            }
        );
      }

      void mirror() {
        const auto facts = std::pair(m_facts.bytes, m_facts.modified);
        m_status = m_inner->status();
        if (m_status == ColumnPreviewStatus::Still) {
          m_stillEntry = m_resolved.target;
        }
        m_facts = m_inner->facts();
        m_facts.bytes = facts.first;
        m_facts.modified = facts.second;
        m_showsText = m_inner->showsText();
        m_showsTable = m_inner->showsTable();
      }

      ColumnPreviewRequest m_request;
      WorkbenchPreviewWorkers m_workers;
      std::function<void()> m_frameNeeded;
      float m_textSize;
      float m_scale;
      CancelToken m_token;
      ResolvedLink m_resolved;
      std::unique_ptr<ColumnPreviewLoad> m_inner;
      bool m_verifying = false;
      bool m_verified = false;
    };
  } // namespace

  bool previewsLinkTarget(const DirectoryEntry& entry) {
    if (!(entry.symlink || entry.type == FileType::Symlink) || entry.linksToDirectory) {
      return false;
    }
    const auto location = entry.location();
    return location.isNative() && location.nativePath().has_value();
  }

  std::unique_ptr<ColumnPreviewLoad> startLinkLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  ) {
    return std::make_unique<LinkLoad>(view, request, workers, std::move(frameNeeded));
  }
} // namespace luciole
