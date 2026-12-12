#include "thumbnails/preview_text.h"

#include "i18n/i18n.h"
#include "imaging/text_document_loader.h"
#include "thumbnails/highlighter_colors.h"
#include "thumbnails/text_route.h"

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
      return {.text = {}, .message = std::move(message), .error = error, .shown = false, .highlights = nullptr};
    }

    PreviewText shownText(const TextDocument& document) {
      auto flat = flatten(document);
      const bool empty = document.facts.bytes == 0 || isEmptyText(document.facts);
      const bool cut = document.state == TextDocumentState::Cut || document.document->widthCapped;
      return {
          .text = std::move(flat.text),
          .message = cut ? i18n::tr("preview.status.truncated") : (empty ? i18n::tr("preview.status.empty") : ""),
          .error = false,
          .shown = true,
          .highlights = flat.spans.empty()
              ? nullptr
              : std::make_shared<const std::vector<PreviewHighlightSpan>>(std::move(flat.spans)),
      };
    }
  } // namespace

  PreviewText previewText(std::string bytes, bool truncated, std::string_view name, std::string_view contentType) {
    const auto document = textDocument(
        UserFileContent{.bytes = std::move(bytes), .truncated = truncated, .identity = {}},
        {.name = name,
         .contentType = contentType,
         .presentation = TextPresentation::Source,
         .limits = kPreviewTextLimits}
    );
    switch (document.state) {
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
          document.message.empty() ? i18n::tr("preview.load.read-failed")
                                   : i18n::tr("preview.text.read-failed", "reason", document.message),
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
} // namespace luciole
