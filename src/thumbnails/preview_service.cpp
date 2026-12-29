#include "thumbnails/preview_service.h"

#include "fs/entry_access.h"
#include "fs/gio_interop.h"
#include "i18n/i18n.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/font_facts.h"
#include "thumbnails/font_preview.h"
#include "thumbnails/preview_text.h"
#include "thumbnails/text_route.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <format>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>

namespace {
  bool sameSource(const luciole::DirectoryEntry& a, const luciole::DirectoryEntry& b) {
    return a.id == b.id
        && a.location() == b.location()
        && a.displayName() == b.displayName()
        && luciole::sameIcon(a.icon, b.icon)
        && a.access.read == b.access.read
        && a.identity() == b.identity()
        && a.etag() == b.etag()
        && a.size == b.size
        && a.modifiedSeconds == b.modifiedSeconds
        && a.contentRevision == b.contentRevision
        && a.contentType == b.contentType
        && a.type == b.type
        && a.symlink == b.symlink;
  }
  std::string stamp(const struct stat& s) {
    return std::format(
        "{}:{}:{}:{}:{}:{}:{}", s.st_dev, s.st_ino, s.st_size, s.st_mtim.tv_sec, s.st_mtim.tv_nsec, s.st_ctim.tv_sec,
        s.st_ctim.tv_nsec
    );
  }
  struct TextResult {
    std::string text, message;
    bool error = false;
    // The preview is ready: it has text, or the file is empty.
    bool shown = false;
    std::shared_ptr<const std::vector<luciole::PreviewHighlightSpan>> highlights = nullptr;
    std::shared_ptr<const luciole::TextDocument> recolor = nullptr;
  };
  TextResult readText(const luciole::DirectoryEntry& entry, GCancellable* cancel) {
    using namespace luciole;
    const auto location = entry.location();
    const auto path = location.nativePath();
    if (!path) {
      return {{}, i18n::tr("preview.status.remote-file")};
    }
    const GioPtr<GFileInfo> fs(
        g_file_query_filesystem_info(gioFile(location).get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE, cancel, nullptr)
    );
    if (!fs
        || !g_file_info_has_attribute(fs.get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE)
        || g_file_info_get_attribute_boolean(fs.get(), G_FILE_ATTRIBUTE_FILESYSTEM_REMOTE)) {
      return {{}, i18n::tr("preview.status.remote-file")};
    }
    struct File {
      int fd;
      ~File() {
        if (fd >= 0) {
          ::close(fd);
        }
      }
    } file{::open(path->c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat before{};
    if (file.fd < 0 || ::fstat(file.fd, &before) < 0) {
      return {{}, i18n::tr("preview.status.read-error"), true};
    }
    if (!S_ISREG(before.st_mode)) {
      return {{}, i18n::tr("preview.status.no-text")};
    }
    if ((entry.size && *entry.size != static_cast<std::uint64_t>(before.st_size))
        || (entry.modifiedSeconds && *entry.modifiedSeconds != static_cast<std::uint64_t>(before.st_mtim.tv_sec))) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    const GioPtr<GFileInfo> info(g_file_query_info(
        gioFile(location).get(),
        G_FILE_ATTRIBUTE_ID_FILE "," G_FILE_ATTRIBUTE_ID_FILESYSTEM "," G_FILE_ATTRIBUTE_ETAG_VALUE
                                 "," G_FILE_ATTRIBUTE_TIME_CHANGED
                                 ",time::changed-nsec," G_FILE_ATTRIBUTE_TIME_CHANGED_USEC,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancel, nullptr
    ));
    const auto identity = entry.identity();
    const auto etag = entry.etag();
    if (!info
        || (identity && readFileIdentity(info.get()) != identity)
        || (etag && (!g_file_info_get_etag(info.get()) || *etag != g_file_info_get_etag(info.get())))) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    if (entry.contentRevision && readChangeRevision(info.get()) != entry.contentRevision) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    constexpr std::size_t limit = luciole::kTextDocumentReadBytes;
    std::string bytes;
    std::array<char, 4096> buffer{};
    while (bytes.size() < limit && !g_cancellable_is_cancelled(cancel)) {
      const auto count = ::read(file.fd, buffer.data(), std::min(buffer.size(), limit - bytes.size()));
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count < 0) {
        return {{}, i18n::tr("preview.status.read-error"), true};
      }
      if (!count) {
        break;
      }
      bytes.append(buffer.data(), static_cast<std::size_t>(count));
    }
    struct stat after{}, named{};
    if (g_cancellable_is_cancelled(cancel)) {
      return {};
    }
    if (::fstat(file.fd, &after) < 0
        || ::lstat(path->c_str(), &named) < 0
        || stamp(before) != stamp(after)
        || stamp(before) != stamp(named)) {
      return {{}, i18n::tr("preview.status.file-changed")};
    }
    const bool truncated = static_cast<std::uint64_t>(before.st_size) > bytes.size();
    auto excerpt = previewText(std::move(bytes), truncated, entry.name, entry.contentType.value_or(""));
    return {std::move(excerpt.text), std::move(excerpt.message),    excerpt.error,
            excerpt.shown,           std::move(excerpt.highlights), std::move(excerpt.recolor)};
  }

  bool showsText(const luciole::DirectoryEntry& entry) {
    return entry.contentType && luciole::readsAsText(entry.name, *entry.contentType);
  }

  // The walk only counts native folders, so others get no contents row.
  bool countsFolderTotals(const luciole::DirectoryEntry& entry) {
    return entry.type == luciole::FileType::Directory && !entry.symlink && entry.location().isNative();
  }
} // namespace

struct luciole::PreviewService::State : std::enable_shared_from_this<State> {
  State(ThumbnailService& shared, std::chrono::milliseconds highlighterDelay)
      : thumbnails(shared), highlightDelay(highlighterDelay) {}
  PreviewSnapshot view;
  ThumbnailService& thumbnails;
  PreviewMetadataService metadata;
  FolderTotalsService totals;
  std::shared_ptr<const FileIconImage> pendingImage;
  GioPtr<GCancellable> cancel;
  std::function<void()> changed;
  std::uint64_t serial = 0;
  int pixels = 0;
  ThumbnailOptions options;
  std::string colors; // fontSheetVariant of the shown entry
  std::size_t folderSizeLimit = std::numeric_limits<std::size_t>::max();
  TimeFormat timeFormat = TimeFormat::Hour24;
  bool running = false, pending = false, alive = true, folderTotals = true;
  std::size_t coloring = 0;                 // external highlighter runs not yet answered
  luciole::HighlighterDelay highlightDelay; // the start of the next one, once the selection has rested
  void resetSelection() {
    ++serial;
    pending = false;
    highlightDelay.cancel();
    if (cancel) {
      g_cancellable_cancel(cancel.get());
    }
    view = {};
    pendingImage.reset();
    // Lets the shared service cancel the superseded decode now rather than at the next frame.
    thumbnails.endFrame();
  }
  void syncMetadata() {
    view.metadata = metadata.fields();
    // Remote files are never probed; busy() can still be true for them while a superseded probe winds down.
    view.metadataPending = metadata.busy() && view.entry->location().isNative();
  }
  void imageChanged() {
    if (!pendingImage || !pendingImage->ready) {
      return;
    }
    if (pendingImage->pixels) {
      view.image = pendingImage;
    }
    view.imageUpgradeFailed = !pendingImage->pixels;
    view.status = view.image && view.image->pixels ? PreviewStatus::Ready : PreviewStatus::Unavailable;
    view.message = !pendingImage->pixels && view.image ? i18n::tr("preview.status.low-resolution") : std::string();
    pendingImage.reset();
  }
  void notify() {
    if (changed) {
      changed();
    }
  }
  void start() {
    if (!alive || running || !pending || !view.entry) {
      return;
    }
    pending = false;
    running = true;
    cancel.reset(g_cancellable_new());
    struct Work {
      std::shared_ptr<State> owner;
      DirectoryEntry entry;
      std::uint64_t serial;
    };
    auto* work = new Work{shared_from_this(), *view.entry, serial};
    const GioPtr<GTask> task(g_task_new(
        nullptr, cancel.get(),
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* task = G_TASK(result);
          auto& work = *static_cast<Work*>(g_task_get_task_data(task));
          const auto state = work.owner;
          const std::unique_ptr<TextResult> text(static_cast<TextResult*>(g_task_propagate_pointer(task, nullptr)));
          state->running = false;
          if (state->alive && work.serial == state->serial && text) {
            state->view.text = std::move(text->text);
            state->view.message = std::move(text->message);
            state->view.highlights = std::move(text->highlights);
            state->view.status = text->error ? PreviewStatus::Error
                : text->shown                ? PreviewStatus::Ready
                                             : PreviewStatus::Unavailable;
            if (text->recolor) { // the external highlighter colors unknown languages once the selection has rested
              state->highlightDelay.arm([self = state.get(), serial = work.serial, name = work.entry.name,
                                         recolor = std::move(text->recolor)] mutable {
                ++self->coloring;
                luciole::startPreviewHighlighter(
                    std::move(recolor), name, self->cancel.get(),
                    [state = self->shared_from_this(), serial](auto spans) {
                      --state->coloring;
                      if (state->alive && serial == state->serial && spans) {
                        state->view.highlights = std::move(spans);
                        state->notify();
                      }
                    }
                );
              });
            }
            state->notify();
          }
          state->start();
        },
        nullptr
    ));
    g_task_set_task_data(task.get(), work, [](gpointer p) { delete static_cast<Work*>(p); });
    g_task_run_in_thread(task.get(), [](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
      auto result = std::make_unique<TextResult>(readText(static_cast<Work*>(data)->entry, cancel));
      g_task_return_pointer(task, result.release(), [](gpointer p) { delete static_cast<TextResult*>(p); });
    });
  }
};
luciole::PreviewService::PreviewService(ThumbnailService& thumbnails, std::chrono::milliseconds highlighterDelay)
    : m_state(std::make_shared<State>(thumbnails, highlighterDelay)) {
  const std::weak_ptr<State> weak = m_state;
  m_state->metadata.setChangedCallback([weak] {
    if (const auto state = weak.lock(); state && state->alive && state->view.entry) {
      state->syncMetadata();
      state->notify();
    }
  });
  m_state->totals.setChangedCallback([weak] {
    if (const auto state = weak.lock(); state && state->alive && state->view.entry) {
      state->view.totals = state->totals.snapshot();
      state->notify();
    }
  });
}
void luciole::PreviewService::thumbnailsChanged() {
  if (!m_state->alive || !m_state->pendingImage) {
    return;
  }
  m_state->imageChanged();
  m_state->notify();
}
void luciole::PreviewService::setFolderTotals(bool enabled) {
  m_state->folderTotals = enabled;
  if (!enabled && m_state->view.totals.phase != FolderTotalsPhase::Idle) {
    m_state->totals.clear();
    m_state->view.totals = {};
    m_state->notify();
  }
}
void luciole::PreviewService::setFolderSizeLimit(std::size_t items) {
  if (items == m_state->folderSizeLimit) {
    return;
  }
  m_state->folderSizeLimit = items;
  m_state->totals.setItemLimit(items);
  // The shown folder's totals were counted under the old limit; count it again under the new one.
  const auto& entry = m_state->view.entry;
  if (!m_state->folderTotals || !entry || !countsFolderTotals(*entry)) {
    return;
  }
  const std::array<DirectoryEntry, 1> root = {*entry};
  (void)m_state->totals.start(root);
  m_state->view.totals = m_state->totals.snapshot();
  m_state->notify();
}
void luciole::PreviewService::setTimeFormat(TimeFormat timeFormat) {
  if (timeFormat == m_state->timeFormat) {
    return;
  }
  m_state->timeFormat = timeFormat;
  if (m_state->view.entry) {
    m_state->metadata.show(*m_state->view.entry, m_state->options, timeFormat);
    m_state->syncMetadata();
    m_state->notify();
  }
}
luciole::PreviewService::~PreviewService() {
  clear();
  m_state->alive = false;
  m_state->highlightDelay.cancel();
  m_state->changed = {};
}
void luciole::PreviewService::clear() {
  m_state->totals.clear();
  m_state->metadata.clear();
  if (!m_state->view.entry && !m_state->pendingImage && !m_state->pending) {
    return;
  }
  m_state->resetSelection();
}
void luciole::PreviewService::show(
    std::optional<DirectoryEntry> entry, int pixels, std::shared_ptr<const FileIconImage> prepared, bool largeSheets
) {
  // Pictures are made at the size asked, up to the preview limit; font sheets only for the zoomable page.
  const bool sized = entry
      && entry->contentType
      && (entry->contentType->starts_with("image/") || (largeSheets && isFontContentType(*entry->contentType)));
  pixels = ThumbnailService::pixelSizeClass(pixels, sized ? ThumbnailPurpose::Preview : ThumbnailPurpose::Thumbnail);
  if (!entry) {
    if (m_state->view.entry) {
      clear();
      m_state->notify();
    }
    return;
  }
  const auto& options = m_state->thumbnails.options();
  // A font sheet is drawn in the theme's colors.
  auto colors = fontSheetVariant(entry->contentType.value_or(""));
  const bool unchanged = m_state->view.entry
      && sameSource(*entry, *m_state->view.entry)
      && options == m_state->options
      && colors == m_state->colors;
  if (unchanged
      && (pixels == m_state->pixels
          || (pixels < m_state->pixels && !m_state->view.imageUpgradeFailed && !largeSheets)
          || showsText(*entry))) {
    if (prepared && prepared->pixels && (!m_state->view.image || !m_state->view.image->pixels)) {
      m_state->view.image = std::move(prepared);
      m_state->view.status = PreviewStatus::Ready;
      m_state->view.message =
          m_state->view.imageUpgradeFailed ? i18n::tr("preview.status.low-resolution") : std::string();
      m_state->notify();
    }
    return;
  }
  if (unchanged && m_state->view.image && m_state->view.image->pixels) {
    prepared = m_state->view.image;
  }
  m_state->resetSelection();
  auto& state = *m_state;
  state.pixels = pixels;
  state.options = options;
  state.colors = std::move(colors);
  state.view.entry = *entry;
  state.metadata.show(*entry, options, state.timeFormat);
  state.syncMetadata();
  // Folder contents are calculated once per selection: a new selection supersedes the running walk, while the same
  // folder keeps its totals across preview size changes.
  if (state.folderTotals && countsFolderTotals(*entry)) {
    if (!unchanged) {
      const std::array<DirectoryEntry, 1> root = {*entry};
      (void)state.totals.start(root);
    }
    state.view.totals = state.totals.snapshot();
  } else {
    state.totals.clear();
  }
  state.view.status = PreviewStatus::Unavailable;
  // The view shows the type icon while loading or when nothing renders, and the Details card names the type, so
  // only real failures need a message.
  state.view.message.clear();
  if (entry->type == luciole::FileType::Regular && !entry->symlink && luciole::entryAccess(*entry).read != false) {
    state.view.status = PreviewStatus::Loading;
    if (showsText(*entry)) {
      state.pending = true;
      state.start();
    } else {
      if (prepared && prepared->pixels) {
        state.view.image = std::move(prepared);
        state.view.status = PreviewStatus::Ready;
      }
      state.pendingImage = state.thumbnails.request(*entry, pixels, true, ThumbnailPurpose::Preview);
      state.imageChanged();
      if (!state.pendingImage && !state.view.image) {
        state.view.status = PreviewStatus::Unavailable;
      }
    }
  }
  state.notify();
}
void luciole::PreviewService::setChangedCallback(std::function<void()> callback) {
  m_state->changed = std::move(callback);
}
const luciole::PreviewSnapshot& luciole::PreviewService::snapshot() const { return m_state->view; }
bool luciole::PreviewService::busy() const {
  return m_state->metadata.busy()
      || m_state->running
      || m_state->pending
      || m_state->pendingImage != nullptr
      || m_state->coloring > 0
      || m_state->highlightDelay.pending();
}
