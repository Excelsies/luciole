#pragma once

#include "fs/folder_totals.h"
#include "model/directory_options.h"
#include "thumbnails/highlighter_delay.h"
#include "thumbnails/preview_highlight.h"
#include "thumbnails/preview_metadata.h"
#include "thumbnails/thumbnail_service.h"

namespace luciole {
  enum class PreviewStatus { Empty, Loading, Ready, Unavailable, Error };
  struct PreviewSnapshot {
    std::optional<DirectoryEntry> entry;
    PreviewStatus status = PreviewStatus::Empty;
    std::string text, message;
    std::shared_ptr<const std::vector<PreviewHighlightSpan>> highlights;
    std::shared_ptr<const FileIconImage> image;
    bool imageUpgradeFailed = false;
    MetadataFields metadata;
    // The metadata probe hasn't answered yet so `metadata` is still incomplete.
    bool metadataPending = false;
    FolderTotalsSnapshot totals;
  };
  // One current selection, at most one text worker and, when folder totals are enabled, one folder-totals walk for a
  // selected directory. Superseded work never publishes. Images come from the shared ThumbnailService, whose owner
  // forwards its change notifications to thumbnailsChanged().
  class PreviewService {
  public:
    // `highlighterDelay`: how long a text file stays the selection before the external highlighter starts on it.
    explicit PreviewService(
        ThumbnailService& thumbnails, std::chrono::milliseconds highlighterDelay = kHighlighterDelay
    );
    ~PreviewService();
    // `pixels` is the longer side wanted. Pictures are made at that size up to the preview limit; a font sheet only
    // when `largeSheets` is set, which the Workbench's zoomable page does, and otherwise at most 1,024 pixels.
    void show(
        std::optional<DirectoryEntry> entry, int pixels, std::shared_ptr<const FileIconImage> prepared = {},
        bool largeSheets = false
    );
    void clear();
    void thumbnailsChanged();
    void setFolderTotals(bool enabled);
    void setChangedCallback(std::function<void()> callback);
    // Counts the shown folder again under the new limit.
    void setFolderSizeLimit(std::size_t items);
    // Formats the shown entry's dates again under the new clock.
    void setTimeFormat(TimeFormat timeFormat);
    const PreviewSnapshot& snapshot() const;
    bool busy() const;

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
