#include "test_check.h"
#include "thumbnails/quick_preview_text.h"

#include <print>
#include <string>

// What the quick preview holds large: a file's text, not the sentence that says why a file is not shown.
namespace {
  using namespace luciole;

  PreviewSnapshot snapshotOf(PreviewStatus status, std::string text, const std::string& name, const std::string& type) {
    PreviewSnapshot snapshot;
    snapshot.status = status;
    snapshot.text = std::move(text);
    DirectoryEntry entry{
        .id = 1, .place = {}, .name = name, .size = std::nullopt, .modifiedSeconds = std::nullopt
    };
    entry.contentType = type;
    snapshot.entry = std::move(entry);
    return snapshot;
  }

  void aFilesTextIsHeldLarge() {
    const auto shown = snapshotOf(PreviewStatus::Ready, "int main() {}\n", "a.cpp", "text/x-c++src");
    TEST_CHECK(quickPreviewShowsText(shown));
    TEST_CHECK(!quickPreviewLoadsText(shown));
  }

  void aRefusalSentenceIsNot() {
    const auto refused = snapshotOf(
        PreviewStatus::Unavailable, "This file holds a private key, so it is not shown.", "id_ed25519",
        "text/x-ssh-private-key"
    );
    TEST_CHECK(!quickPreviewShowsText(refused));
    TEST_CHECK(!quickPreviewLoadsText(refused));
    const auto failed = snapshotOf(PreviewStatus::Error, "This file could not be read.", "a.txt", "text/plain");
    TEST_CHECK(!quickPreviewShowsText(failed));
  }

  void aTextFileStillLoadingHoldsItsRoom() {
    const auto loading = snapshotOf(PreviewStatus::Loading, "", "a.txt", "text/plain");
    TEST_CHECK(!quickPreviewShowsText(loading));
    TEST_CHECK(quickPreviewLoadsText(loading));
    TEST_CHECK(!quickPreviewLoadsText(snapshotOf(PreviewStatus::Loading, "", "a.png", "image/png")));
  }
} // namespace

int main() {
  aFilesTextIsHeldLarge();
  aRefusalSentenceIsNot();
  aTextFileStillLoadingHoldsItsRoom();
  std::println("quick-preview-text: all checks passed");
  return 0;
}
