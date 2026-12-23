#pragma once

#include "thumbnails/preview_service.h"
#include "thumbnails/text_route.h"

// What the quick preview does with the text of a file it follows.
namespace luciole {
  // The snapshot holds text the quick preview can show large: a file's text, not the sentence that says why a file is
  // not shown.
  inline bool quickPreviewShowsText(const PreviewSnapshot& view) {
    return view.status == PreviewStatus::Ready && !view.text.empty();
  }

  // A text file whose text is on its way, which the large size already holds room for.
  inline bool quickPreviewLoadsText(const PreviewSnapshot& view) {
    return view.status == PreviewStatus::Loading
        && view.entry
        && view.entry->contentType
        && readsAsText(view.entry->name, *view.entry->contentType);
  }
} // namespace luciole
