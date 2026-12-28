#include "app/page/preview_edit_engine.h"

#include "app/page/preview_edit_table.h"
#include "app/page/preview_edit_text.h"
#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/log.h"
#include "fs/background_job.h"
#include "fs/file_visibility.h"
#include "fs/listing_hidden.h"
#include "fs/native_listing.h"
#include "fs/posix_fd.h"
#include "fs/xdg_dirs.h"
#include "i18n/i18n.h"
#include "imaging/text_encoding.h"
#include "model/private_key.h"
#include "ui/controls/drop_later.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/flex.h"
#include "ui/controls/markdown_view.h"
#include "ui/workbench/text_scale.h"

#include <algorithm>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <glib.h>
#include <limits>
#include <string>
#include <unordered_set>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace luciole {
  namespace {
    constexpr Logger kLog("text-engine");
    // The engine's names.
    constexpr std::string_view kMarkdown = "Markdown";
    constexpr std::string_view kPlainText = "Plain Text";

    std::string clockTime() {
      const std::time_t now = std::time(nullptr);
      std::tm local{};
      ::localtime_r(&now, &local);
      return std::format("{:02}:{:02}:{:02}", local.tm_hour, local.tm_min, local.tm_sec);
    }

    // Whether the listing of its folder has the file as a hidden one.
    bool listedAsHidden(const Location& file, std::string_view name) {
      const auto folder = file.parent().and_then(&Location::nativePath);
      const Fd open(folder ? ::open(folder->c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1);
      return hiddenByName(name, open.valid() ? readHiddenNames(open.get()) : std::unordered_set<std::string>{});
    }
  } // namespace

  namespace {
    // A file longer than the limit is refused, or judged by its start when this is a probe.
    std::expected<EngineFile, std::string> readStart(const Location& location, const CancelToken& token, bool probe) {
      // The checks that need no read come first, so a file they refuse is not read.
      if (auto refused = editRefusal(location)) {
        return std::unexpected(std::move(*refused));
      }
      auto read = readUserFile(location, probe ? kEngineProbeBytes : kEngineByteLimit, token);
      if (!read) {
        return std::unexpected(readRefusal(read.error()));
      }
      if (read->truncated && !probe) {
        return std::unexpected(i18n::tr(kTooLargeForEngineKey));
      }
      const auto& bytes = read->bytes;
      if (containsPrivateKey(bytes)) {
        return std::unexpected(i18n::tr("editing.unavailable.private-key"));
      }
      // UTF-16 and UTF-32 text has NUL bytes; so has a file that is not text.
      const char* end = nullptr;
      const bool valid = g_utf8_validate_len(bytes.data(), bytes.size(), &end) != FALSE;
      // A probe may end inside a character, which has at most four bytes.
      const bool cut = read->truncated && bytes.data() + bytes.size() - end < 4;
      if (bytes.contains('\0') || (!valid && !cut)) {
        return std::unexpected(i18n::tr("editing.unavailable.not-utf8"));
      }
      return EngineFile{
          .bytes = std::move(read->bytes),
          .identity = read->identity,
          .place = std::move(read->place),
          .mode = read->mode
      };
    }
  } // namespace

  std::expected<EngineFile, std::string> readEngineFile(const Location& location, const CancelToken& token) {
    return readStart(location, token, false);
  }

  std::expected<EngineFile, std::string> probeEngineFile(const Location& location, const CancelToken& token) {
    return readStart(location, token, true);
  }

  void startEngineFileRead(
      Location location, const CancelToken& token, bool probe,
      std::move_only_function<void(std::expected<EngineFile, std::string>)> done
  ) {
    using Reply = std::expected<EngineFile, std::string>;
    runJob<Reply>(
        token, [location = std::move(location), token, probe] { return readStart(location, token, probe); },
        [done = std::move(done)](JobResult<Reply> reply) mutable {
          done(reply ? std::move(*reply) : std::unexpected(readRefusal(reply.error())));
        }
    );
  }

  void startEditLook(
      Location location, NamesLeftOut leftOut, const CancelToken& token,
      std::move_only_function<void(std::optional<std::string> refusal)> done
  ) {
    using Refusal = std::optional<std::string>;
    // The text the user is in stays, so the sentence names the file it is about.
    const auto name = location.displayName().value_or(std::string());
    runJob<Refusal>(
        token,
        [location = std::move(location), leftOut, token, name] -> Refusal {
          std::error_code ignored;
          if (const auto path = location.nativePath(); path && std::filesystem::is_symlink(*path, ignored)) {
            return i18n::tr("editing.target.link", "name", name);
          }
          if (leftOut.backups && isEditorBackup(name, FileType::Regular)) {
            return i18n::tr("editing.target.backup", "name", name);
          }
          if (leftOut.hidden && listedAsHidden(location, name)) {
            return i18n::tr("editing.target.hidden", "name", name);
          }
          if (auto refused = editRefusal(location, name)) {
            return refused;
          }
          const auto read = readUserFile(location, kEngineProbeBytes, token);
          if (!read) {
            return readRefusal(read.error(), name);
          }
          if (read->identity.size > kEngineByteLimit) {
            return i18n::tr("editing.target.too-large", "name", name);
          }
          if (containsPrivateKey(read->bytes)) {
            return i18n::tr("editing.target.private-key", "name", name);
          }
          if (read->bytes.contains('\0') && !detectWideText(read->bytes)) {
            return i18n::tr("editing.target.not-utf8", "name", name);
          }
          return std::nullopt;
        },
        [done = std::move(done), name](JobResult<Refusal> reply) mutable {
          done(reply ? std::move(*reply) : readRefusal(reply.error(), name));
        }
    );
  }

  EngineEditSession::CopyTiming EngineEditSession::copyTiming(std::size_t bytes) {
    using std::chrono::milliseconds;
    constexpr std::size_t kSmall = std::size_t{1024} * 1024;
    constexpr milliseconds kSoon{2'000};
    constexpr milliseconds kLater{5'000};
    constexpr milliseconds kLongest{60'000};
    if (bytes <= kSmall) {
      return {.first = kSoon, .apart = kLater};
    }
    const auto above = static_cast<std::int64_t>(std::min(bytes, kEngineByteLimit) - kSmall);
    const auto apart = kLater + (kLongest - kLater) * above / static_cast<std::int64_t>(kEngineByteLimit - kSmall);
    return {.first = kLater, .apart = apart};
  }

  EngineEditSession::EngineEditSession(
      std::shared_ptr<incant::Engine> engine, std::optional<std::chrono::milliseconds> copyInterval
  )
      : m_engine(std::move(engine)), m_text(m_engine), m_copyInterval(copyInterval) {
    m_text.onModified = [this] {
      planCopy();
      if (m_formatted != nullptr) {
        m_formatted->textChanged();
      }
      if (m_events.edited) {
        m_events.edited();
      }
    };
    m_text.onRefused = [this](const std::string& reason) {
      if (m_events.refused) {
        m_events.refused(i18n::tr("editing.engine.edit-refused", "reason", reason));
      }
    };
    m_text.onClosed = [this] {
      m_copyTimer.stop();
      m_neverSent = m_events.typedAhead && m_events.typedAhead();
      sayClosed();
    };
  }

  EngineEditSession::~EngineEditSession() = default;

  std::string EngineEditSession::closedSentence() const {
    if (!m_text.stopped()) {
      return i18n::tr("editing.engine.failed-on-file");
    }
    if (!m_text.modified()) {
      return i18n::tr("editing.engine.stopped");
    }
    if (!m_copy) {
      return i18n::tr("editing.engine.stopped-without-copy");
    }
    return copyMisses() ? i18n::tr("editing.engine.stopped-with-older-copy", "time", m_copyTime)
                        : i18n::tr("editing.engine.stopped-with-copy");
  }

  bool EngineEditSession::copyMisses() const { return m_neverSent || m_copyRevision != m_text.revision(); }

  void EngineEditSession::sayClosed() {
    if (m_events.refused) {
      m_events.refused(closedSentence());
    }
  }

  void EngineEditSession::forgetCopy() {
    m_copyTimer.stop();
    m_copy.reset();
    m_copyStarted.reset();
    m_copiedRevision = 0;
    ++m_copyEpoch;
  }

  void EngineEditSession::planCopy() {
    if (!m_text.modified() && !m_text.closed()) {
      forgetCopy(); // there is nothing to keep, and the next change is copied as the first one is
      return;
    }
    const bool due = m_text.modified() && m_text.revision() != m_copiedRevision && !m_text.closed();
    if (due && !m_copying && !m_copyTimer.active()) {
      auto [delay, apart] = copyTiming(m_bytes);
      if (m_copyInterval) {
        apart = *m_copyInterval;
        delay = std::min(delay, apart);
      }
      if (m_copyStarted) {
        const auto left = *m_copyStarted + apart - std::chrono::steady_clock::now();
        delay = std::max(delay, std::chrono::ceil<std::chrono::milliseconds>(left));
      }
      m_copyTimer.start(delay, [this] { takeCopy(); });
    }
  }

  void EngineEditSession::takeCopy() {
    if (!m_text.modified() || m_text.closed()) {
      return;
    }
    m_copying = true;
    const auto revision = m_text.revision();
    m_copyStarted = std::chrono::steady_clock::now();
    // The time of the asking: what was typed until then is in the copy.
    m_text.copy([this, revision, epoch = m_copyEpoch, time = clockTime()](auto content) mutable {
      if (!content) {
        m_copying = false;
        return;
      }
      using Reply = std::expected<std::shared_ptr<const RecoveryCopy>, std::string>;
      const std::weak_ptr<int> alive = m_alive;
      const auto size = content->size();
      m_bytes = size;
      runJob<Reply>(
          CancelToken{}, [bytes = std::move(*content)] { return RecoveryCopy::write(stateHome() / "luciole", bytes); },
          [this, alive, revision, epoch, size, time = std::move(time)](JobResult<Reply> reply) mutable {
            if (alive.expired()) {
              return;
            }
            m_copying = false;
            const bool written = reply && *reply;
            if (!written) {
              kLog.warn("no recovery copy of an edited text: {}", reply ? reply->error() : reply.error().message);
            } else {
              m_copiedBytes += size;
            }
            // A copy of a text that was saved or unchanged again meanwhile is not kept.
            if (epoch == m_copyEpoch) {
              // Also after a failure: the next copy is due after another change, not at once.
              m_copiedRevision = revision;
              if (written) {
                m_copy = std::move(**reply);
                m_copyRevision = revision;
                m_copyTime = std::move(time);
              }
            }
            if (m_text.closed()) {
              sayClosed();
            }
            planCopy();
          }
      );
    });
  }

  void EngineEditSession::followStyle(std::filesystem::path file) {
    if (m_text.offers(incant::request::kConfigure)) {
      m_style = std::make_unique<EditorStyle>(m_text, std::move(file));
      m_style->onTabWidth = [this] { followTabs(); };
    }
  }

  void EngineEditSession::followTabs() {
    if (m_view != nullptr) {
      m_view->setTabWidth(m_style ? m_style->tabWidth() : 0);
    }
  }

  void EngineEditSession::requestSave(std::move_only_function<void(SaveBytes save)> done) {
    ++m_saves;
    auto answer = [this, done = std::move(done)](SaveBytes save) mutable {
      --m_saves;
      done(std::move(save));
    };
    if (m_style) {
      m_style->whenKnown([this, answer = std::move(answer)] mutable { tidyThenSave(std::move(answer)); });
    } else {
      tidyThenSave(std::move(answer));
    }
  }

  void EngineEditSession::tidyThenSave(std::move_only_function<void(SaveBytes save)> done) {
    if (m_style) {
      m_style->tidy(); // before the bytes are asked for, so what is typed from now on comes after both
    }
    if (m_formatting && m_formatting->onSave() && m_text.modified() && !m_text.closed()) {
      formatThenSave(std::move(done));
    } else {
      PreviewEditSession::requestSave(std::move(done));
    }
  }

  void EngineEditSession::formatThenSave(std::move_only_function<void(SaveBytes save)> done) {
    PreviewEditSession::requestSave([this, done = std::move(done)](SaveBytes save) mutable {
      if (!save.bytes || !m_formatting->onSave()) { // the settings may have changed meanwhile
        done(std::move(save));
        return;
      }
      // These bytes are what is saved when no better ones come of it.
      auto bytes = *save.bytes;
      const auto revision = save.revision;
      m_formatting->formatForSave(
          std::move(bytes), revision,
          [this, save = std::move(save),
           done = std::move(done)](const std::optional<EditorFormatting::Failure>& failure) mutable {
            if (failure) {
              save.remark = i18n::tr("editing.format.saved-unformatted", "reason", failure->reason);
              done(std::move(save));
              return;
            }
            PreviewEditSession::requestSave([save = std::move(save),
                                             done = std::move(done)](SaveBytes laidOut) mutable {
              done(std::move(laidOut.bytes ? laidOut : save));
            });
          }
      );
    });
  }

  void EngineEditSession::formatWith(std::filesystem::path file, const TextFormatters& formatters) {
    m_formatting = std::make_unique<EditorFormatting>(m_text, std::move(file));
    setFormatters(formatters);
  }

  void EngineEditSession::setFormatters(const TextFormatters& formatters) {
    if (m_formatting) {
      m_formatting->setFormatters(formatters);
      offerFormatting();
    }
  }

  void EngineEditSession::offerFormatting() {
    const bool wanted = m_view != nullptr && m_formatting && m_formatting->available();
    if (!wanted && m_formatCommand != 0 && m_view != nullptr) {
      m_view->retract(std::exchange(m_formatCommand, 0));
    } else if (wanted && m_formatCommand == 0) {
      m_formatCommand = m_view->extend({
          .commands = {{
              .command =
                  {.label = i18n::tr("editing.command.format"),
                   .shortcut = std::nullopt,
                   .run =
                       [this] {
                         if (m_saves == 0) {
                           m_formatting->format(m_events.refused);
                         } else if (!m_formatting->onSave()) { // else the save does it
                           m_events.refused(i18n::tr("editing.format.saving"));
                         }
                       },
                   .glyph = "wand"},
              .key = {.sym = XKB_KEY_f, .modifiers = KeyMod::Ctrl | KeyMod::Shift},
              .mayRun = [this] { return m_formatting->available(); },
          }},
      });
    }
  }

  void EngineEditSession::saved(std::uint64_t revision) {
    m_text.saved(revision);
    if (m_style) {
      m_style->read();
    }
    if (!m_text.modified()) {
      forgetCopy();
    }
  }

  void EngineEditSession::open(std::string_view name, std::string bytes, Opened done) {
    m_bytes = bytes.size();
    m_openedShape = textShape(bytes);
    m_text.open(name, std::move(bytes), [this, done = std::move(done)](std::optional<std::string> refusal) mutable {
      std::expected<void, Refusal> result;
      if (refusal) {
        result = std::unexpected(Refusal{.reason = std::move(*refusal), .ofThisFile = m_engine->answered()});
      }
      done(std::move(result));
    });
  }

  void EngineEditSession::changePlaces(
      std::uint64_t revision, const std::string& from, const std::string& to, const std::vector<std::uint32_t>& starts,
      std::move_only_function<void(bool changed)> done
  ) {
    // Answers in any case: whoever drops it unanswered, as an engine that stops does, makes that a no.
    struct Answer {
      explicit Answer(std::move_only_function<void(bool changed)> to)
          : done(std::make_shared<std::move_only_function<void(bool changed)>>(std::move(to))) {}
      Answer(const Answer&) = delete;
      Answer& operator=(const Answer&) = delete;
      Answer(Answer&&) = delete;
      Answer& operator=(Answer&&) = delete;
      ~Answer() {
        DeferredCall::callLater([done = std::move(done), changed = changed] { (*done)(changed); });
      }
      std::shared_ptr<std::move_only_function<void(bool changed)>> done;
      bool changed = false;
    };
    auto answer = std::make_shared<Answer>(std::move(done));
    if (m_text.closed() || m_text.revision() != revision) {
      return;
    }
    m_text.edit(incant::request::changePlaces(from, to, starts));
    // Any request does: its answer comes after the edit's, which counts only when it was made.
    const auto before = m_text.answeredEdits();
    m_text.ask(incant::request::bracket(0), [this, before, answer = std::move(answer)](const incant::Reply&) {
      answer->changed = m_text.answeredEdits() != before;
    });
  }

  std::unique_ptr<Node> EngineEditSession::makeView(TextClipboard& clipboard, PreviewEditEvents events) {
    m_events = std::move(events);
    auto view = std::make_unique<EngineEditorView>(m_text, clipboard, m_events.line);
    view->hooks = {
        .saveRequested = m_events.saveRequested,
        .escape = m_events.escape,
        .frameNeeded = m_events.frameNeeded,
        .redrawNeeded = m_events.redrawNeeded,
        .modifiers = m_events.modifiers,
        .focusWanted = m_events.focusWanted,
        .menuWanted =
            [this](std::vector<std::vector<EditorCommand>> groups, LayoutRect at) {
              float x = 0;
              float y = 0;
              Node::absolutePosition(m_view, x, y);
              m_events.menuWanted(
                  std::move(groups), {.x = x + at.x, .y = y + at.y, .width = at.width, .height = at.height}
              );
            },
        .usesWanted = m_events.usesWanted,
        .said =
            [this](const std::string& sentence) {
              if (m_events.refused) {
                m_events.refused(m_text.closed() ? closedSentence() : sentence);
              }
            },
        .renameWanted = m_events.renameWanted,
        .declarationWanted = m_events.declarationWanted,
        .jumping = m_events.jumping,
        .goBack = m_events.goBack,
        .mayGoBack = m_events.mayGoBack,
        .leaving = m_events.leaving,
        .wrapWanted = m_events.wrapWanted
            ? [wanted = m_events.wrapWanted, prose = prose()](bool on) { wanted(prose, on); }
            : std::function<void(bool)>(),
    };
    view->setWrapped(prose() ? m_wrapsProse : m_wrapsCode);
    if (m_textSize > 0) {
      view->setTextSize(m_textSize);
    }
    view->setCompletesWhileTyping(m_completes);
    if (m_events.actions) {
      (void)view->extend({.actions = m_events.actions});
    }
    m_view = view.get();
    followTabs();
    m_formatCommand = 0;
    offerFormatting();
    m_shown = true;
    followChanges();
    if (m_text.closed()) {
      sayClosed();
    }
    if (m_text.language() != kMarkdown || !m_events.formattedWanted) {
      return view;
    }
    (void)view->extend({
        .commands = {{
            .command =
                {.label = i18n::tr("editing.formatted.show"),
                 .shortcut = std::nullopt,
                 .run = [wanted = m_events.formattedWanted] { wanted(true); },
                 .glyph = "eye"},
            .key = {.sym = XKB_KEY_m, .modifiers = KeyMod::Ctrl | KeyMod::Shift},
            .mayRun = [this] { return !m_text.closed(); },
        }},
    });
    auto views = std::make_unique<Flex>();
    views->setDirection(FlexDirection::Vertical);
    views->setAlign(FlexAlign::Stretch);
    view->setFlexGrow(1);
    views->addChild(std::move(view));
    m_views = views.get();
    return views;
  }

  std::optional<bool> EngineEditSession::formatted() const {
    if (m_views == nullptr || (m_text.closed() && m_formatted == nullptr)) {
      return std::nullopt;
    }
    return m_formatted != nullptr;
  }

  void EngineEditSession::setFormatted(bool formatted) {
    if (this->formatted().value_or(formatted) == formatted) {
      return;
    }
    if (!formatted) {
      const auto line = m_formatted->moved() ? std::optional(m_formatted->topLine()) : std::nullopt;
      // The view may be what is calling, so it goes once it has returned.
      dropLater(m_views->removeChild(std::exchange(m_formatted, nullptr)));
      m_view->setShown(m_shown);
      if (line) {
        m_view->scrollToLine(*line);
      }
      return;
    }
    auto view = std::make_unique<MarkdownView>(m_text, m_view->topLine());
    view->hooks = {
        .frameNeeded = m_events.frameNeeded,
        .saveRequested = m_events.saveRequested,
        .closed = [wanted = m_events.formattedWanted] { wanted(false); },
        .linkOpened = m_events.linkOpened,
    };
    if (m_textSize > 0) {
      view->setTextSize(m_textSize);
    }
    view->setTextScale(systemTextScale());
    view->setFlexGrow(1);
    m_view->setShown(false);
    m_formatted = static_cast<MarkdownView*>(m_views->addChild(std::move(view)));
    m_formatted->setShown(m_shown);
  }

  // The events stay: an answer that comes without a view may still change modified().
  void EngineEditSession::dropView() {
    m_changeMarks.reset();
    m_view = nullptr;
    m_views = nullptr;
    m_formatted = nullptr;
  }

  void EngineEditSession::markChanges(std::optional<Location> file) {
    if (file != m_marked) {
      m_marked = std::move(file);
      followChanges();
    }
  }

  void EngineEditSession::completeWhileTyping(bool completes) {
    m_completes = completes;
    if (m_view != nullptr) {
      m_view->setCompletesWhileTyping(completes);
    }
  }

  bool EngineEditSession::prose() const { return m_text.language() == kMarkdown || m_text.language() == kPlainText; }

  void EngineEditSession::setWraps(bool prose, bool code) {
    m_wrapsProse = prose;
    m_wrapsCode = code;
    if (m_view != nullptr) {
      m_view->setWrapped(this->prose() ? prose : code);
    }
  }

  void EngineEditSession::followChanges() {
    m_changeMarks.reset();
    if (m_marked && m_view != nullptr && !m_text.closed()) {
      m_changeMarks = std::make_unique<EditorChangeMarks>(*m_view, m_text, m_engine, *m_marked);
    }
  }

  InputArea* EngineEditSession::focusArea() const {
    return m_formatted != nullptr ? &m_formatted->inputArea() : m_view != nullptr ? &m_view->keyArea() : nullptr;
  }

  bool EngineEditSession::key(const InputArea::KeyData& key) {
    return m_formatted != nullptr ? m_formatted->key(key) : m_view != nullptr && m_view->key(key);
  }

  void EngineEditSession::reload(std::string&& bytes) {
    m_bytes = bytes.size();
    m_text.reload(std::move(bytes));
    if (m_view != nullptr) {
      m_text.whenSettled([turn = m_view->line().turn()] {}); // a key after it is for the text there is then
    }
    if (m_formatted != nullptr) {
      m_formatted->textChanged();
    }
  }

  std::optional<TextPlace> EngineEditSession::place() const {
    const auto& rows = m_text.rows();
    return m_restoring ? m_restoring : std::optional(TextPlace{.line = rows.caretLine, .column = rows.caretColumn});
  }

  void EngineEditSession::restore(TextPlace place) {
    m_restoring = place;
    seek(place, m_view != nullptr ? std::optional(m_view->line().turn()) : std::nullopt);
  }

  void EngineEditSession::seek(TextPlace place, std::optional<EditorLine::Turn> turn) {
    m_text.ask(
        incant::request::read({{.firstLine = place.line, .lineCount = 1}}),
        [this, alive = std::weak_ptr<int>(m_alive), revision = m_text.revision(), place,
         turn = std::move(turn)](const incant::Reply& reply) mutable {
          if (alive.expired() || m_text.closed() || !m_restoring) {
            return; // the place it had stays the one to keep, or another one was gone to
          }
          if (revision != m_text.revision()) {
            seek(place, std::move(turn)); // in the text as it is now
            return;
          }
          const auto* const lines = std::get_if<incant::Lines>(&reply);
          const bool moved = m_text.rows().caretLine + m_text.rows().caretColumn > 0;
          if (moved || lines == nullptr || (turn && !turn->valid())) {
            m_restoring.reset();
            return;
          }
          if (place.line >= lines->lineCount) {
            seek({.line = lines->lineCount - 1, .column = std::numeric_limits<std::uint32_t>::max()}, std::move(turn));
            return;
          }
          if (lines->parts.empty() || lines->parts.front().rows.empty()) {
            m_restoring.reset();
            return;
          }
          const auto& row = lines->parts.front().rows.front();
          // The text may be another one by now; a place inside a character counts as the one before it.
          const auto position = row.position + std::min(place.column, static_cast<std::uint32_t>(row.text.size()));
          if (m_view != nullptr) {
            m_view->goTo(position);
          } else {
            m_text.move(incant::request::select({{.anchor = position, .head = position}}));
          }
          m_text.whenSettled([this, turn = std::move(turn)] { m_restoring.reset(); });
        }
    );
  }

  std::optional<std::uint32_t> EngineEditSession::caret() const {
    return m_view != nullptr ? m_view->caretPosition() : std::nullopt;
  }

  void EngineEditSession::showEditor() {
    m_restoring.reset(); // this is where to go now
    if (m_formatted != nullptr) {
      m_events.formattedWanted(false); // a place in the text is seen in the editor
    }
  }

  void EngineEditSession::goTo(std::uint32_t position) {
    showEditor();
    if (m_view != nullptr) {
      m_view->goTo(position);
    }
  }

  void EngineEditSession::goToName(const std::string& name, std::uint32_t line) {
    showEditor();
    if (m_view == nullptr) {
      return;
    }
    m_text.scan(
        std::string(name),
        [this, alive = std::weak_ptr<int>(m_alive), turn = m_view->line().turn(), name,
         line](const incant::Reply& reply) {
          if (alive.expired() || m_text.closed() || m_view == nullptr || !turn.valid()) {
            return;
          }
          const auto* const found = std::get_if<incant::Places>(&reply);
          if (found == nullptr || found->places.empty()) {
            m_view->goToLine(turn, line);
            m_events.refused(i18n::tr("editing.places.name-gone", "name", name));
            return;
          }
          const auto away = [line](const incant::Place& place) {
            return place.line < line ? line - place.line : place.line - line;
          };
          m_view->goTo(std::ranges::min_element(found->places, {}, away)->start);
        }
    );
  }

  void EngineEditSession::setShown(bool shown) {
    if (m_view != nullptr && shown != m_shown) {
      m_shown = shown;
      if (m_formatted != nullptr) {
        m_formatted->setShown(shown);
      } else {
        m_view->setShown(shown);
      }
    }
  }

  void EngineEditSession::update(float textSize) {
    if (m_view == nullptr) {
      return;
    }
    if (textSize != m_textSize) {
      m_textSize = textSize;
      m_view->setTextSize(textSize);
      if (m_formatted != nullptr) {
        m_formatted->setTextSize(textSize);
      }
    }
    if (m_formatted != nullptr) {
      m_formatted->setTextScale(systemTextScale());
      m_formatted->update();
    } else if (m_shown) {
      m_view->update();
    }
  }

  std::expected<std::string, std::string> EngineEditSession::fileBytes() const {
    return std::unexpected(i18n::tr("editing.engine.no-content"));
  }

  void EngineEditSession::requestFileBytes(FileBytes done) {
    using Reply = std::expected<std::string, std::string>;
    m_missing.clear();
    if (m_text.stopped() && m_copy) {
      if (copyMisses()) {
        m_missing = i18n::tr("editing.engine.missing-after", "time", m_copyTime);
      }
      const std::weak_ptr<int> alive = m_alive;
      runJob<Reply>(
          CancelToken{}, [copy = m_copy] { return copy->read(); },
          [alive, done = std::move(done)](JobResult<Reply> reply) mutable {
            if (!alive.expired()) {
              done(reply ? std::move(*reply) : std::unexpected(reply.error().message));
            }
          }
      );
      return;
    }
    auto take = [done = std::move(done)](auto content) mutable {
      using ContentError = incant::EditedText::ContentError;
      if (content) {
        done(std::move(*content));
      } else {
        done(
            std::unexpected(
                i18n::tr(
                    content.error() == ContentError::Lost ? "editing.engine.text-lost" : "editing.engine.no-content"
                )
            )
        );
      }
    };
    if (m_text.closed()) {
      m_text.copy(std::move(take));
    } else {
      m_text.content(std::move(take));
    }
  }

  FileShape EngineEditSession::shape(std::string_view bytes) const { return textShape(bytes); }
} // namespace luciole
