#pragma once

#include "fs/directory_session.h"
#include "fs/interned_text.h"
#include "model/thumbnail_options.h"
#include "thumbnails/file_icon_cache.h"

#include <chrono>
#include <optional>
#include <string>

namespace luciole {
  // The type thumbnails go by: the system's; but a file played by its name (namedMedia) goes by a video or audio type
  // of its own, so it gets the poster the preview kind already treats it as playable for. The cache keeps the entry as
  // listed.
  InternedText thumbnailContentType(const DirectoryEntry& source);

  // Adapted from Noctalia's ThumbnailService acquire/release and worker publication model.
  // One process-wide cache for browsing thumbnails and preview images: one memory budget, one decoder pool.
  // Cells borrow immutable prepared pixels; the shared texture cache owns upload and residency.
  class ThumbnailService {
  public:
    // Safety caps only: released images normally leave when they go unseen past an idle limit.
    static constexpr std::size_t kResidentBudget = 256U * 1024U * 1024U;
    static constexpr std::size_t kMaxEntries = 4096;
    // Whether reading a local path may go over a network; the Local policy generates nothing there. Called on
    // worker threads.
    using NetworkFilesystemCheck = std::function<bool(const std::string& path)>;
    ThumbnailService();
    explicit ThumbnailService(NetworkFilesystemCheck networkFilesystem);
    // Concurrent decoder helpers: a quarter of the CPUs, at least two and at most six.
    static std::size_t decoders();
    ~ThumbnailService();
    ThumbnailService(const ThumbnailService&) = delete;
    ThumbnailService& operator=(const ThumbnailService&) = delete;
    // Preview requests decode images up to kMaxPreviewImageSide, ignore the browsing policy, and take the next free
    // decoder ahead of thumbnails. A preview never asks an installed thumbnailer after a built-in decoder failed;
    // `installedOnly` says no built-in decoder reads this file, so only an installed thumbnailer is asked, in a
    // preview too, and the request is refused when none is registered for the file's type.
    std::shared_ptr<const FileIconImage> request(
        const DirectoryEntry& source, int pixels, bool visible = true,
        ThumbnailPurpose purpose = ThumbnailPurpose::Thumbnail, bool installedOnly = false
    );
    // Whether an installed thumbnailer is registered for the system type `contentType`; empty until the discovery of
    // them has finished, which then calls the changed callback.
    std::optional<bool> installedThumbnailer(const std::string& contentType) const;
    static int pixelSizeClass(int pixels, ThumbnailPurpose purpose);
    // With a row size, borrow only the matching thumbnail. Previews and drags use the largest ready image.
    std::shared_ptr<const FileIconImage>
    prepared(const DirectoryEntry& source, std::optional<int> thumbnailPixels = {});
    bool touch(const std::shared_ptr<const FileIconImage>& image, bool visible);
    void synchronizeSources(const DirectorySnapshot& snapshot);
    // How long a released image stays resident before it is dropped, by kind, and how often that is checked. The
    // defaults are the working values; tests shorten them. Set before the first request: the sweep timer keeps the
    // period it was armed with, and a period of zero or less throws std::invalid_argument.
    struct Retention {
      std::chrono::milliseconds thumbnail{std::chrono::minutes(5)};
      std::chrono::milliseconds preview{std::chrono::seconds(30)};
      std::chrono::milliseconds sweep{std::chrono::seconds(30)};
    };
    void setRetention(const Retention& retention);
    void setOptions(ThumbnailOptions options);
    const ThumbnailOptions& options() const;
    void setChangedCallback(std::function<void()> callback);
    void clearCache();
    // Starts queued work and cancels work nobody holds. Released images stay resident until they go unseen for five
    // minutes (thirty seconds for previews) or the safety budget evicts the least recently used.
    void endFrame();
    bool clearing() const;
    const std::string& error() const;
    std::size_t reservedBytes() const;
    std::size_t activeJobs() const;
    std::size_t queuedJobs() const;
    // Cancel only this location's cached/queued/in-flight reads before explicit drive removal.
    void releaseLocation(const Location& root);
    bool readingLocation(const Location& root) const;

  private:
    struct State;
    std::shared_ptr<State> m_state;
  };
} // namespace luciole
