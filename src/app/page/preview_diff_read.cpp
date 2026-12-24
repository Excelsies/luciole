#include "app/page/preview_diff_read.h"

#include "core/log.h"
#include "fs/background_job.h"
#include "fs/file_error.h"
#include "fs/user_file_save.h"
#include "i18n/i18n.h"
#include "incant/engine_path.h"
#include "model/private_key.h"

#include <glib.h>
#include <string_view>
#include <utility>

namespace luciole {
  namespace {
    constexpr Logger kLog("changes");
    constexpr std::string_view kNoChangesKey = "diff-view.note.no-changes";
    constexpr std::string_view kGitFailedKey = "diff-view.refused.git";

    // The sentences for one of the two texts.
    struct TextKeys {
      std::string_view tooLarge;
      std::string_view privateKey;
      std::string_view notText;
    };
    constexpr TextKeys kNewerKeys{
        .tooLarge = "diff-view.refused.too-large",
        .privateKey = "diff-view.refused.private-key",
        .notText = "diff-view.refused.not-text",
    };
    constexpr TextKeys kOlderKeys{
        .tooLarge = "diff-view.refused.committed-too-large",
        .privateKey = "diff-view.refused.committed-private-key",
        .notText = "diff-view.refused.committed-not-text",
    };

    std::unexpected<ComparisonRefusal> refuse(std::string_view key) {
      return std::unexpected(ComparisonRefusal{.sentence = i18n::tr(key)});
    }

    // The key of what stands against comparing `text`; empty for nothing.
    std::string_view textRefusal(std::string_view text, const TextKeys& keys) {
      if (containsPrivateKey(text)) {
        return keys.privateKey;
      }
      // UTF-16 and UTF-32 text has NUL bytes; so has a file that is not text.
      const bool plain = !text.contains('\0') && g_utf8_validate_len(text.data(), text.size(), nullptr) != FALSE;
      return plain ? std::string_view() : keys.notText;
    }

    std::expected<std::string, ComparisonRefusal> readNewer(const Location& location, const CancelToken& token) {
      auto read = readUserFile(location, kDiffByteLimit, token);
      if (!read) {
        return std::unexpected(
            ComparisonRefusal{
                .sentence = i18n::tr("diff-view.refused.read", "reason", read.error().message),
                .passing = read.error().kind == FileErrorKind::Changed,
            }
        );
      }
      if (read->truncated) {
        return refuse(kNewerKeys.tooLarge);
      }
      if (const auto key = textRefusal(read->bytes, kNewerKeys); !key.empty()) {
        return refuse(key);
      }
      return std::move(read->bytes);
    }

    std::string_view failureKey(git::ReadProblem problem) {
      switch (problem) {
      case git::ReadProblem::TooLarge:
        return kOlderKeys.tooLarge;
      case git::ReadProblem::TooLong:
        return "diff-view.refused.too-long";
      case git::ReadProblem::Missing:
        return "diff-view.refused.missing";
      case git::ReadProblem::Cancelled:
        return "common.cancelled-message";
      case git::ReadProblem::Failed:
        return kGitFailedKey;
      }
      std::unreachable();
    }

    ComparisonOffer offerFor(const Location& location, const CancelToken& token) {
      ComparisonOffer out;
      const auto path = location.isNative() ? location.nativePath() : std::nullopt;
      auto program = incant::findEngine(incant::EnginePlaces::fromProcess());
      if (!path || !program) {
        return out;
      }
      out.program = std::move(*program);
      const auto status = git::examine(*path, token);
      out.state = status.state;
      if (status.state == git::FileState::Unchanged) {
        out.reason = i18n::tr(kNoChangesKey);
      } else if (status.state == git::FileState::Unknown) {
        if (!token.cancelled()) {
          kLog.warn("git could not compare {}: {}", *path, status.detail);
        }
        out.reason = i18n::tr(kGitFailedKey);
      } else if (status.size > kDiffByteLimit) {
        out.reason = i18n::tr(kOlderKeys.tooLarge);
      }
      return out;
    }
  } // namespace

  std::expected<ComparedFile, ComparisonRefusal>
  readComparedFile(const Location& location, const KnownVersion& known, const CancelToken& token) {
    const auto path = location.isNative() ? location.nativePath() : std::nullopt;
    if (!path) {
      return refuse(kGitFailedKey);
    }
    ComparedFile out;
    out.status = git::examine(*path, token);
    if (out.status.state == git::FileState::Outside || out.status.state == git::FileState::Unknown) {
      if (!token.cancelled()) {
        kLog.warn("git could not compare {}: {}", *path, out.status.detail);
      }
      return refuse(kGitFailedKey);
    }
    if (out.status.state == git::FileState::Unchanged && !known) {
      return refuse(kNoChangesKey);
    }
    auto newer = readNewer(location, token);
    if (!newer) {
      return std::unexpected(std::move(newer.error()));
    }
    out.newer = std::move(*newer);
    if (known == out.status.object) {
      return out;
    }
    auto committed = git::readCommitted(out.status, kDiffByteLimit, token);
    if (!committed) {
      if (!token.cancelled()) {
        kLog.warn("git did not give the committed version of {}: {}", *path, committed.error().detail);
      }
      return refuse(failureKey(committed.error().problem));
    }
    out.older = std::move(committed->bytes).value_or(std::string());
    out.renamedFrom = std::move(committed->renamedFrom);
    if (const auto key = textRefusal(*out.older, kOlderKeys); !key.empty()) {
      return refuse(key);
    }
    return out;
  }

  void startComparedFileRead(
      Location location, KnownVersion known, const CancelToken& token,
      std::move_only_function<void(std::expected<ComparedFile, ComparisonRefusal>)> done
  ) {
    using Reply = std::expected<ComparedFile, ComparisonRefusal>;
    runJob<Reply>(
        token,
        [location = std::move(location), known = std::move(known), token] {
          return readComparedFile(location, known, token);
        },
        [done = std::move(done)](JobResult<Reply> reply) mutable {
          done(
              reply ? std::move(*reply)
                    : std::unexpected(ComparisonRefusal{.sentence = std::move(reply.error().message)})
          );
        }
    );
  }

  void startComparisonOffer(
      Location location, const CancelToken& token, std::move_only_function<void(ComparisonOffer)> done
  ) {
    runJob<ComparisonOffer>(
        token, [location = std::move(location), token] { return offerFor(location, token); },
        [done = std::move(done)](JobResult<ComparisonOffer> reply) mutable {
          done(reply ? std::move(*reply) : ComparisonOffer{});
        }
    );
  }
} // namespace luciole
