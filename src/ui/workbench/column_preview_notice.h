#pragma once

#include "ui/workbench/column_preview_loads.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace luciole {
  // A sentence a column preview shows in place of a file's content, with the short label for the header.
  struct PreviewNotice {
    std::string sentence;
    std::string badge;
  };

  // Whether the system has no type for the file: none, or application/octet-stream.
  bool unknownContentType(std::string_view type);

  // The bytes a notice checks for its format's signature.
  inline constexpr std::size_t kNoticeHeadBytes = 4096;

  // For a file named as a format the previews know but this build cannot show or play: a 3D model format without a
  // reader (see modelFormat), a picture format that is not typed as an image, or a sound or video format no player
  // here reads. "This is an FBX model, which this build cannot show." with the badge "Unsupported". The name alone
  // is a guess: see confirmedFormatNotice. None for any other name.
  std::optional<PreviewNotice> unsupportedFormatNotice(std::string_view fileName);

  // Whether a name and a system type may be a notice's format: the format has a signature to check, or has none and
  // the system does not know the type (empty or application/octet-stream).
  bool formatNoticeMayApply(std::string_view fileName, std::string_view contentType);

  // Whether the name is of a format that is saved compressed, so that its first bytes make the system call it an
  // archive: the notice is checked before the archive listing, and the file is listed when its bytes are not the
  // format's.
  bool formatNoticePrecedesArchive(std::string_view fileName);

  // The notice for a file whose name says a format and whose first `head` bytes confirm it: they carry the format's
  // signature, or the format has none and the type is unknown. None when they do not, so the file is what it was
  // before the notice existed.
  std::optional<PreviewNotice>
  confirmedFormatNotice(std::string_view fileName, std::string_view head, std::string_view contentType);

  // For a picture the decoder refused: the notice of the format its name says, when the name is in the notice table and
  // the format has no signature or `head`, the file's first bytes, carries it. None otherwise, so the decoder's own
  // sentence stands. `namedFormatNeedsHead` says whether the bytes are needed to tell. `unsupported`: the decoder's
  // answer was "unsupported", which for a picture ImageMagick reads means the sandbox could not run it, so the
  // notice that names what it needs is the sentence, found by the file's first bytes when its name says nothing; the
  // TIFF sentence only for a file of content type `contentType` image/tiff.
  std::optional<PreviewNotice> namedFormatNotice(
      std::string_view fileName, std::string_view head, bool unsupported = false, std::string_view contentType = {}
  );
  bool namedFormatNeedsHead(std::string_view fileName, bool unsupported = false);

  // What a picture the decoder refused says: no loader for its format, a decoder error, or a size past what is
  // decoded. "This picture format is not supported." ("Unsupported"), "This picture could not be read." ("Read
  // error") and "This picture is too large to preview." ("Too large").
  PreviewNotice unsupportedPictureNotice();
  PreviewNotice unreadablePictureNotice();
  PreviewNotice largePictureNotice();
  // "This file holds no picture in its first part, and its other parts are not read." ("No picture"): a valid file
  // with nothing to show.
  PreviewNotice noPicturePictureNotice();
  // "This picture took too long to read." ("Timed out"): the helper was stopped, which says nothing of the file.
  PreviewNotice timedOutPictureNotice();
  // "This picture's format is not allowed by the reader's safety rules." ("Refused"): the sandboxed reader's policy
  // refused a step, which says nothing of the file's damage.
  PreviewNotice refusedPictureNotice();

  // The load for a ColumnPreviewKind::Notice file: it reads the first kNoticeHeadBytes bytes (none when the format
  // has no signature) and shows the sentence and badge of confirmedFormatNotice with the status Failed; when the
  // bytes do not confirm, it becomes the load of `request.fallback`. Throws std::invalid_argument for a name that no
  // notice fits.
  std::unique_ptr<ColumnPreviewLoad> startNoticeLoad(
      ColumnPreviewView& view, const ColumnPreviewRequest& request, const WorkbenchPreviewWorkers& workers,
      std::function<void()> frameNeeded
  );
} // namespace luciole
