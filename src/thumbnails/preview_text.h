#pragma once

#include "core/log.h"
#include "formats/styled_text.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/preview_highlight.h"

#include <exception>
#include <expected>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The side pane's text, made by the text engine: what the pane's label shows for a file's bytes.
namespace luciole {
  // The pane's widget limits: the label lays out every line, so the excerpt stays small.
  inline constexpr formats::StyledTextLimits kPreviewTextLimits{.bytes = 8192, .lines = 200, .columns = 240};

  // What a worker answers with: `work`'s result, or, when it throws, `failed`'s after one warning line. The engine
  // reports a broken invariant by throwing, and a worker's answer must never.
  template <class Work, class Failed> auto unlessItThrows(std::string_view what, Work&& work, Failed&& failed) {
    try {
      return std::forward<Work>(work)();
    } catch (const std::exception& error) {
      logWarn("[preview] {} failed: {}", what, error.what());
      return std::forward<Failed>(failed)();
    }
  }

  struct PreviewText {
    // Line N of the file is line N; a tab is four spaces, a line cut at the column limit ends in "…". A file that
    // cannot be shown has the sentence that says why here, wrapping in the page, unless text no encoding reads, which
    // has none.
    std::string text;
    std::string message; // the status badge's label, a few words; empty when the text needs none
    bool error = false;
    bool shown = false; // the preview is ready: it has text, or the file is empty
    std::shared_ptr<const std::vector<PreviewHighlightSpan>> highlights;
    // Set when the external highlighter may add colors: pass it to startPreviewHighlighter once the text shows.
    std::shared_ptr<const TextDocument> recolor;
  };

  // The engine calls a worker answers with. Callers use the defaults; a test gives ones that throw, as the engine does
  // for a broken invariant, to see the worker answer with the failure.
  using TextDocumentMaker = TextDocument (*)(std::expected<UserFileContent, FileError>, const TextRequest&);
  using ColorSpansOf = std::vector<formats::ColorSpan> (*)(const TextDocument&, std::string_view, GCancellable*);

  // Worker-only. The pane's excerpt of the bytes it read: the engine's Source document flattened to text and colors.
  // `truncated` says the file holds more than the bytes. The content type is the system's, empty when it named none.
  PreviewText previewText(
      std::string bytes, bool truncated, std::string_view name, std::string_view contentType,
      TextDocumentMaker make = textDocument
  );

  // The same for a document the engine already made from them, whatever state it is in. `name` and `contentType` are
  // the file's, for the sentence of a file typed as text that no encoding reads.
  PreviewText previewTextOf(
      const std::shared_ptr<const TextDocument>& document, std::string_view name, std::string_view contentType
  );

  // The label's color spans for `colors`, byte offsets into the document's shownText, over the same text as the
  // document's PreviewText; none for no colors, or when the colored text is not the shown one.
  std::shared_ptr<const std::vector<PreviewHighlightSpan>>
  previewHighlights(const TextDocument& document, std::span<const formats::ColorSpan> colors);

  // Runs the external highlighter on a worker for the document of a PreviewText and flattens its colors to spans over
  // the same text. `done` runs on the calling thread's main context, also when `cancel` was cancelled or the
  // highlighter gave no colors, with none.
  void startPreviewHighlighter(
      std::shared_ptr<const TextDocument> document, std::string name, GCancellable* cancel,
      std::move_only_function<void(std::shared_ptr<const std::vector<PreviewHighlightSpan>>)> done,
      ColorSpansOf colorsOf = highlighterSpans
  );
} // namespace luciole
