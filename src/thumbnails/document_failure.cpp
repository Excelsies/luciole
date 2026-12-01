#include "i18n/i18n.h"
#include "thumbnails/document_preview.h"

std::string luciole::documentFailureMessage(DocumentFailure failure) {
  switch (failure) {
  case DocumentFailure::Unreadable:
    break;
  case DocumentFailure::TooLarge:
    return i18n::tr("thumbnails.document-preview.this-document-is-too-large-to-preview");
  case DocumentFailure::Protected:
    return i18n::tr("thumbnails.document-preview.this-document-is-password-protected-so-its");
  case DocumentFailure::Empty:
    return i18n::tr("thumbnails.document-preview.this-document-file-is-empty");
  case DocumentFailure::PrivateKey:
    return i18n::tr("thumbnails.document-preview.this-file-holds-private-key-so-it");
  case DocumentFailure::NotLocal:
    return i18n::tr("thumbnails.document-preview.only-local-files-are-shown-as-documents");
  case DocumentFailure::Cancelled:
    return i18n::tr("thumbnails.document-preview.reading-was-cancelled");
  }
  return i18n::tr("thumbnails.document-preview.this-document-could-not-be-read");
}
