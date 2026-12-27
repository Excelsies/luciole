#include "app/page/preview_edit_listing.h"

#include <expected>
#include <utility>

namespace luciole {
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
    m_look = Look{.revision = revision, .token = token, .same = std::nullopt};
    // No content is wanted, only which revision the file is. A file that cannot be read is not the one that was.
    startUserFileRead(m_file, 0, token, [this, token](std::expected<UserFileContent, FileError> file) {
      if (token.cancelled()) {
        return; // this listing is gone
      }
      m_look->same = file && sameRevision(file->identity, m_look->revision);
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
    if (m_look && m_look->same) {
      const auto ended = *std::exchange(m_look, std::nullopt);
      // A save since then wrote another revision, and a change listed since then may be one the look came before.
      if (ended.revision != revision || (*ended.same && ended.outdated)) {
        look(revision);
      } else {
        seen.changed = !*ended.same;
      }
    }
    return seen;
  }
} // namespace luciole
