#include "i18n/i18n.h"
#include "thumbnails/document_preview.h"

std::string luciole::documentFailureMessage(DocumentFailure failure) {
  switch (failure) {
  case DocumentFailure::Unreadable:
    break;
  case DocumentFailure::TooLarge:
    return i18n::tr("preview.document.too-large");
  case DocumentFailure::Protected:
    return i18n::tr("preview.document.password-protected");
  case DocumentFailure::Empty:
    return i18n::tr("preview.document.empty");
  case DocumentFailure::PrivateKey:
    return i18n::tr("preview.private-key.file-not-shown");
  case DocumentFailure::NotLocal:
    return i18n::tr("preview.document.not-local");
  case DocumentFailure::Cancelled:
    return i18n::tr("preview.load.cancelled");
  }
  return i18n::tr("preview.document.read-failed");
}
