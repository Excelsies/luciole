#include "app/page/project_uses.h"

#include "core/deferred_call.h"
#include "fs/background_job.h"

#include <utility>
#include <variant>

namespace luciole {
  ProjectUses::ProjectUses(
      std::filesystem::path program, std::string name, std::filesystem::path edited, std::function<void(Found)> found,
      std::function<void(const End&)> ended
  )
      : m_program(std::move(program)), m_name(std::move(name)), m_edited(std::move(edited)), m_found(std::move(found)),
        m_ended(std::move(ended)) {
    using Reply = std::shared_ptr<const Listing>;
    runJob<Reply>(
        m_token,
        [edited = m_edited, token = m_token] {
          auto project = projectOf(edited);
          auto files = listProject(project, token);
          return std::make_shared<const Listing>(std::move(project.root), std::move(files));
        },
        [this, alive = std::weak_ptr<int>(m_alive)](JobResult<Reply> reply) {
          if (alive.expired()) {
            return;
          }
          if (!reply) {
            end(reply.error().message);
            return;
          }
          m_listing = std::move(*reply);
          m_end.cut = m_listing->files.cut;
          m_end.by = m_listing->files.by;
          for (const auto& folder : m_listing->files.unread) {
            leaveOut({.name = folder, .why = LeftOutFor::Folder});
          }
          readOn();
        }
    );
  }

  ProjectUses::~ProjectUses() { m_token.cancel(); }

  void ProjectUses::readOn() {
    m_end.files = m_next;
    if (m_next >= m_listing->files.names.size()) {
      end({});
      return;
    }
    runJob<Candidates>(
        m_token,
        [listing = m_listing, next = m_next, name = m_name, edited = m_edited, token = m_token] {
          return readCandidates(listing->root, listing->files.names, next, name, edited, token);
        },
        [this, alive = std::weak_ptr<int>(m_alive)](JobResult<Candidates> reply) {
          if (alive.expired()) {
            return;
          }
          if (!reply) {
            end(reply.error().message);
          } else {
            scan(std::move(*reply));
          }
        }
    );
  }

  void ProjectUses::scan(Candidates read) {
    m_next = read.next;
    for (auto& file : read.leftOut) {
      leaveOut(std::move(file));
    }
    if (read.files.empty()) {
      readOn();
      return;
    }
    if (!m_document) {
      auto engine = incant::Engine::start(m_program);
      if (!engine) {
        end(engine.error());
        return;
      }
      m_document = std::make_unique<incant::Document>(std::move(*engine));
    }
    m_owed = read.files.size();
    for (auto& file : read.files) {
      m_document->send(
          incant::request::scan(m_name, std::filesystem::path(file.name).filename().native(), std::move(file.bytes)),
          [this, name = file.name, identity = file.identity](incant::Reply reply) {
            answered(name, identity, std::move(reply));
          }
      );
    }
  }

  void ProjectUses::answered(const std::string& name, const UserFileIdentity& identity, incant::Reply reply) {
    --m_owed;
    if (m_document->stopped()) {
      if (m_owed == 0) {
        end(m_document->engine().reason());
      }
      return;
    }
    if (const auto* const failure = std::get_if<incant::Failure>(&reply)) {
      leaveOut({.name = name, .why = LeftOutFor::Engine, .reason = failure->message});
    }
    if (auto* uses = std::get_if<incant::Places>(&reply); uses != nullptr && !uses->places.empty()) {
      m_places += uses->places.size();
      m_end.cut = m_end.cut || uses->places.size() >= kMostInFile;
      const std::weak_ptr<int> alive = m_alive;
      const auto found = m_found; // which may drop this search
      found({.file = m_listing->root / name, .name = name, .places = std::move(uses->places), .identity = identity});
      if (alive.expired()) {
        return;
      }
    }
    if (m_owed > 0) {
      return;
    }
    if (m_places >= kMostPlaces) {
      m_end.files = m_next;
      m_end.cut = m_end.cut || m_next < m_listing->files.names.size();
      end({});
    } else {
      readOn();
    }
  }

  void ProjectUses::leaveOut(LeftOutFile file) {
    if (m_end.leftOutCount++ < kMostNamed) {
      m_end.leftOut.push_back(std::move(file));
    }
  }

  void ProjectUses::end(std::string failure) {
    m_token.cancel();
    m_end.failure = std::move(failure);
    m_listing.reset();
    // The engine may be what is calling, so it goes once it has returned.
    if (m_document) {
      DeferredCall::callLater([document = std::shared_ptr<incant::Document>(std::move(m_document))] {});
    }
    const auto ended = m_ended; // which may destroy this, and what it is given with it
    const auto end = m_end;
    ended(end);
  }
} // namespace luciole
