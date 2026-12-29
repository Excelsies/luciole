#include "app/page/preview_edit_listing.h"

#include "core/log.h"

#include <expected>
#include <utility>

namespace luciole {
  namespace {
    constexpr Logger kLog("preview-edit");
  } // namespace

  EditedListing::EditedListing(const DirectoryEntry& entry, std::function<void()> looked)
      : m_file(entry.location()), m_folder(m_file.parent()), m_id(entry.id), m_seen(factsOf(entry)),
        m_looked(std::move(looked)) {}

  EditedListing::~EditedListing() {
    if (m_look) {
      m_look->token.cancel();
    }
  }

  EditedListing::Facts EditedListing::factsOf(const DirectoryEntry& entry) {
    const auto& tags = entry.tags;
    return {
        .size = entry.size,
        .modified = entry.modifiedSeconds,
        .nanoseconds = tags.etag ? std::optional(tags.etagNanoseconds) : std::nullopt,
        .device = tags.identity ? std::optional(tags.device) : std::nullopt,
        .inode = tags.identity ? std::optional(tags.inode) : std::nullopt,
    };
  }

  bool EditedListing::lists(const Facts& facts, const UserFileIdentity& revision) {
    return facts.size == revision.size
        && std::cmp_equal(facts.modified.value_or(0), revision.modifiedSeconds)
        && (!facts.nanoseconds || std::cmp_equal(*facts.nanoseconds, revision.modifiedNanoseconds))
        && (!facts.inode || (facts.device == revision.device && facts.inode == revision.inode));
  }

  void EditedListing::look(const UserFileIdentity& revision) {
    if (m_look && !m_look->same) {
      m_look->outdated = true;
      return;
    }
    const CancelToken token;
    m_look = Look{.revision = revision, .token = token, .same = std::nullopt, .found = {}};
    // No content is wanted, only which revision the file is. A file that cannot be read is not the one that was.
    startUserFileRead(m_file, 0, token, [this, token](std::expected<UserFileContent, FileError> file) {
      if (token.cancelled()) {
        return; // this listing is gone
      }
      m_look->found = file ? file->identity : UserFileIdentity{};
      m_look->same = file && sameRevision(file->identity, m_look->revision);
      // Found unchanged: a change from here on is a new one, also when this result is never taken.
      if (*m_look->same) {
        m_told.reset();
      }
      m_looked();
    });
  }

  EditedListing::Seen EditedListing::see(const DirectoryEntry& entry, const UserFileIdentity& revision, bool saving) {
    Seen seen;
    const bool savedFile =
        m_saved && entry.tags.identity && entry.tags.device == m_saved->device && entry.tags.inode == m_saved->inode;
    if (entry.id != m_id || savedFile) {
      m_id = entry.id;
      m_awaited = false;
      m_saved.reset();
      m_seen = {}; // another file, also when it has the facts of the one before the save
      seen.relisted = true;
    }
    const Facts now = factsOf(entry);
    if (!now.size || !now.modified || saving) {
      return seen;
    }
    if (now != m_seen) {
      m_seen = now;
      if (!lists(now, revision)) {
        look(revision);
      }
    }
    seen.changed = ended(revision);
    return seen;
  }

  bool EditedListing::ended(const UserFileIdentity& revision) {
    if (!m_look || !m_look->same) {
      return false;
    }
    const auto done = *std::exchange(m_look, std::nullopt);
    // A save since then wrote another revision, and a change told since then may be one the look came before.
    if (done.revision != revision || (*done.same && done.outdated)) {
      look(revision);
      return false;
    }
    if (*done.same || done.found == m_told) {
      return false;
    }
    m_told = done.found;
    return true;
  }

  void EditedListing::watch(const std::filesystem::path& place) {
    m_watch = DirectoryWatch::start(place.parent_path(), [this, place](const std::filesystem::path& path) {
      // The folder is named when it is moved or renamed itself, which takes the file from its place too.
      if (path == place || path == place.parent_path()) {
        m_touched = true;
        m_looked();
      }
    });
    if (!m_watch) {
      kLog.warn("cannot watch {} for changes to the edited file", place.parent_path().string());
    }
  }

  bool EditedListing::changedOnDisk(const UserFileIdentity& revision, bool saving) {
    // While a save runs, what the watch tells may be that save: compared once it settled.
    if (!m_watch || saving) {
      return false; // without a watch, see() tells what a look found
    }
    if (std::exchange(m_touched, false)) {
      look(revision);
    }
    return ended(revision);
  }
} // namespace luciole
