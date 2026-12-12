#include "thumbnails/preview_text.h"

#include "fs/gio_ptr.h"
#include "i18n/i18n.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/text_route.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace luciole {
  namespace {
    // The lines joined as the label shows them, with the colors as byte ranges of that text.
    struct Flat {
      std::string text;
      std::vector<PreviewHighlightSpan> spans;
    };

    void appendRun(Flat& flat, const formats::StyledRun& run) {
      const auto begin = flat.text.size();
      for (const char c : run.text) {
        if (c == '\t') {
          flat.text += "    ";
        } else {
          flat.text += c;
        }
      }
      const auto slot = highlighterSlot(run.role);
      if (!slot) {
        return;
      }
      if (!flat.spans.empty() && flat.spans.back().end == begin && flat.spans.back().color == *slot) {
        flat.spans.back().end = flat.text.size();
      } else {
        flat.spans.push_back({.begin = begin, .end = flat.text.size(), .color = *slot});
      }
    }

    Flat flatten(const TextDocument& document) {
      Flat flat;
      if (document.document->blocks.empty()) {
        return flat;
      }
      const auto& lines = document.document->blocks.front().lines;
      for (std::size_t index = 0; index < lines.size(); ++index) {
        for (const auto& run : lines[index].runs) {
          appendRun(flat, run);
        }
        if (lines[index].continues) {
          flat.text += "…";
        }
        // Every line but the last ends in a break; the last does when the file's does or more lines follow.
        if (index + 1 < lines.size() || document.facts.text.finalNewline || document.document->linesCapped) {
          flat.text += '\n';
        }
      }
      return flat;
    }

    PreviewText refused(std::string message, bool error = false) {
      return {
          .text = {},
          .message = std::move(message),
          .error = error,
          .shown = false,
          .highlights = nullptr,
          .recolor = nullptr
      };
    }

    std::shared_ptr<const std::vector<PreviewHighlightSpan>> spansOf(std::vector<PreviewHighlightSpan> spans) {
      return spans.empty() ? nullptr : std::make_shared<const std::vector<PreviewHighlightSpan>>(std::move(spans));
    }

    PreviewText shownText(const std::shared_ptr<const TextDocument>& shared) {
      const auto& document = *shared;
      auto flat = flatten(document);
      const bool empty = document.facts.bytes == 0 || isEmptyText(document.facts);
      const bool cut = document.state == TextDocumentState::Cut || document.document->widthCapped;
      return {
          .text = std::move(flat.text),
          .message = cut ? i18n::tr("preview.status.truncated") : (empty ? i18n::tr("preview.status.empty") : ""),
          .error = false,
          .shown = true,
          .highlights = spansOf(std::move(flat.spans)),
          .recolor = document.unknownLanguage ? shared : nullptr,
      };
    }
  } // namespace

  PreviewText previewText(std::string bytes, bool truncated, std::string_view name, std::string_view contentType) {
    const auto document = std::make_shared<const TextDocument>(textDocument(
        UserFileContent{.bytes = std::move(bytes), .truncated = truncated, .identity = {}},
        {.name = name,
         .contentType = contentType,
         .presentation = TextPresentation::Source,
         .limits = kPreviewTextLimits}
    ));
    switch (document->state) {
    case TextDocumentState::Shown:
    case TextDocumentState::Cut:
      return shownText(document);
    case TextDocumentState::NotText:
      // A file typed as text that no encoding reads says so; one the system could not type shows its icon.
      return refused(textRoute(name, contentType) == TextRoute::Text ? i18n::tr("preview.text.not-text") : "");
    case TextDocumentState::PrivateKey:
      return refused(i18n::tr("preview.private-key.file-not-shown"));
    case TextDocumentState::Container:
      return refused(i18n::tr("preview.private-key.container-not-shown"));
    case TextDocumentState::Unreadable:
      return refused(
          document->message.empty() ? i18n::tr("preview.load.read-failed")
                                    : i18n::tr("preview.text.read-failed", "reason", document->message),
          true
      );
    case TextDocumentState::Changed:
      return refused(i18n::tr("preview.text.changed"));
    case TextDocumentState::Cancelled:
      return {};
    case TextDocumentState::NotInEncoding:
      break;
    }
    throw std::logic_error("the pane names no encoding, so a text cannot be outside one");
  }

  namespace {
    struct HighlightJob {
      std::shared_ptr<const TextDocument> document;
      std::string name;
      std::move_only_function<void(std::shared_ptr<const std::vector<PreviewHighlightSpan>>)> done;
    };

    using HighlightSpans = std::shared_ptr<const std::vector<PreviewHighlightSpan>>;
  } // namespace

  void startPreviewHighlighter(
      std::shared_ptr<const TextDocument> document, std::string name, GCancellable* cancel,
      std::move_only_function<void(std::shared_ptr<const std::vector<PreviewHighlightSpan>>)> done
  ) {
    auto* job = new HighlightJob{.document = std::move(document), .name = std::move(name), .done = std::move(done)};
    const GioPtr<GTask> task(g_task_new(
        nullptr, cancel,
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* task = G_TASK(result);
          auto& job = *static_cast<HighlightJob*>(g_task_get_task_data(task));
          const std::unique_ptr<HighlightSpans> spans(
              static_cast<HighlightSpans*>(g_task_propagate_pointer(task, nullptr))
          );
          job.done(spans ? *spans : nullptr);
        },
        nullptr
    ));
    g_task_set_task_data(task.get(), job, [](gpointer p) { delete static_cast<HighlightJob*>(p); });
    g_task_run_in_thread(task.get(), [](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
      const auto& work = *static_cast<HighlightJob*>(data);
      const TextRequest request{
          .name = work.name, .presentation = TextPresentation::Source, .limits = kPreviewTextLimits
      };
      auto colored = highlighterColors(*work.document, request, cancel);
      auto spans = std::make_unique<HighlightSpans>(colored ? spansOf(flatten(*colored).spans) : nullptr);
      g_task_return_pointer(task, spans.release(), [](gpointer p) { delete static_cast<HighlightSpans*>(p); });
    });
  }
} // namespace luciole
