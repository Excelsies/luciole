#pragma once

#include "formats/styled_text.h"
#include "fs/cancel_token.h"
#include "fs/location.h"
#include "thumbnails/document_preview.h"

#include <expected>
#include <functional>
#include <memory>
#include <string>

namespace luciole {
  struct DocumentRequest {
    Location location;
    std::string name;
    std::string contentType;
  };

  // The document's text as styled blocks, or why there is none.
  using DocumentResult = std::expected<std::shared_ptr<const formats::StyledDocument>, DocumentFailure>;

  // Reads a local Word or OpenDocument text file on a worker, in the resource-limited helper (readDocumentPreview).
  // Text holding private key material is refused. `done` runs once on the calling thread's main context, also after
  // cancellation; callers check their own lifetime there.
  void startDocumentLoad(
      DocumentRequest request, const CancelToken& token, std::move_only_function<void(DocumentResult)> done
  );

  // The bytes of text the document holds.
  std::size_t documentTextBytes(const formats::StyledDocument& document);
} // namespace luciole
