#include "incant/pattern_search.h"

#include "core/deferred_call.h"
#include "core/log.h"

#include <utility>

namespace luciole::incant {
  namespace {
    constexpr Logger kLog("incant");
  } // namespace

  PatternSearch::PatternSearch(
      const std::filesystem::path& program, std::string text, std::string_view pattern, const FindOptions& options,
      Engine::Handler done
  ) {
    auto engine = Engine::start(program, kPatience);
    if (!engine) {
      kLog.warn("no search for a pattern: {}", engine.error());
      DeferredCall::callLater([alive = std::weak_ptr<int>(m_alive), reason = std::move(engine.error()),
                               done = std::make_shared<Engine::Handler>(std::move(done))] {
        if (!alive.expired()) {
          (*done)(Failure{.message = reason, .reason = FailureReason::Stopped});
        }
      });
      return;
    }
    m_engine = std::move(*engine);
    m_document = std::make_unique<Document>(m_engine);
    m_document->send(request::open({}, std::move(text)), nullptr); // a text it refuses has nothing to find in it
    m_document->send(request::find(pattern, options), std::move(done));
  }

  PatternSearch::~PatternSearch() {
    if (m_engine) {
      m_engine->kill();
    }
  }
} // namespace luciole::incant
