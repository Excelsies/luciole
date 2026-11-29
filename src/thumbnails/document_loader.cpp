#include "thumbnails/document_loader.h"

#include "fs/background_job.h"
#include "model/private_key.h"

#include <optional>
#include <string>
#include <utility>

namespace {
  // The text with a line break between lines, as a private key's armor is found.
  std::string joinedLines(const luciole::formats::StyledDocument& document) {
    std::string text;
    for (const auto& block : document.blocks) {
      for (const auto& line : block.lines) {
        text += luciole::formats::joinedText(line);
        text += '\n';
      }
    }
    return text;
  }

  luciole::DocumentResult load(const luciole::DocumentRequest& request, const luciole::CancelToken& token) {
    using luciole::DocumentFailure;
    const auto path = request.location.isNative() ? request.location.nativePath() : std::nullopt;
    if (!path) {
      return std::unexpected(DocumentFailure::NotLocal);
    }
    const auto format = luciole::documentFormat(request.name, request.contentType);
    if (!format) {
      return std::unexpected(DocumentFailure::Unreadable);
    }
    auto document = luciole::readDocumentPreview(*path, *format, token);
    if (!document) {
      return std::unexpected(document.error());
    }
    // The text comes out of compressed XML, so the check is on the text that would be shown.
    if (luciole::containsPrivateKey(joinedLines(*document))) {
      return std::unexpected(DocumentFailure::PrivateKey);
    }
    return std::make_shared<const luciole::formats::StyledDocument>(std::move(*document));
  }
} // namespace

void luciole::startDocumentLoad(
    DocumentRequest request, const CancelToken& token, std::move_only_function<void(DocumentResult)> done
) {
  runJob<DocumentResult>(
      token, [request = std::move(request), token] { return load(request, token); },
      [done = std::move(done)](JobResult<DocumentResult> result) mutable {
        if (result) {
          done(std::move(*result));
        } else {
          done(
              std::unexpected(
                  result.error().kind == FileErrorKind::Cancelled ? DocumentFailure::Cancelled
                                                                  : DocumentFailure::Unreadable
              )
          );
        }
      }
  );
}

std::size_t luciole::documentTextBytes(const formats::StyledDocument& document) {
  std::size_t bytes = 0;
  for (const auto& block : document.blocks) {
    for (const auto& line : block.lines) {
      for (const auto& run : line.runs) {
        bytes += run.text.size();
      }
    }
  }
  return bytes;
}
