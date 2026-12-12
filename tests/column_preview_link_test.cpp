#include "column_preview_fixture.h"
#include "column_preview_rig.h"
#include "media/media_player.h"
#include "render/scene/image_node.h"
#include "scene_capture.h"
#include "test_check.h"
#include "text_tile_view_rig.h"
#include "thumbnails/document_preview.h"
#include "thumbnails/mesh_preview.h"
#include "thumbnails/sheet_preview.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/animated_image_view.h"
#include "ui/controls/label.h"
#include "ui/controls/media_view.h"
#include "ui/controls/mesh_view.h"
#include "ui/controls/table_view.h"
#include "ui/controls/text_tile_view.h"
#include "ui/palette.h"
#include "ui/workbench/column_preview_link.h"
#include "ui/workbench/list_rows.h"
#include "ui/workbench/pdf_pages_view.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <print>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// A symbolic link to a file shows what its target shows: the same kind, loads and zoom, with the badge "Link" and the
// target's path under the kind. A link with no file to show says why, and keeps the page's own card.
namespace {
  namespace fs = std::filesystem;
  using luciole::ColumnPreviewKind;
  using luciole::ColumnPreviewStatus;
  using luciole::test::preview::Clock;
  using luciole::test::preview::Rig;

  constexpr int kWidth = 360;
  constexpr int kHeight = 420;

  // A font of the system's own, never one of the home folder; empty when it has none.
  fs::path firstFont() {
    std::error_code error;
    fs::recursive_directory_iterator walk("/usr/share/fonts", fs::directory_options::skip_permission_denied, error);
    // Bounded by the files under the system's font folder.
    for (; !error && walk != fs::recursive_directory_iterator(); walk.increment(error)) {
      if (walk->path().extension() == ".ttf" && walk->is_regular_file(error)) {
        return walk->path();
      }
    }
    return {};
  }

  // Whether a label of `node` or under it says `text`.
  bool says(const Node& node, std::string_view text) {
    if (const auto* label = dynamic_cast<const Label*>(&node); label != nullptr && label->text() == text) {
      return true;
    }
    return std::ranges::any_of(node.children(), [&](const auto& child) { return says(*child, text); });
  }

  // The links, made before the listing is read: each name says nothing of its target's kind.
  void makeLinks(const fs::path& folder) {
    luciole::test::preview::writeFile(folder / "tone.dfpwm", luciole::test::preview::binaryBytes());
    luciole::test::preview::writeFile(
        folder / "letter.rtf", "{\\rtf1\\ansi A letter in rich text, long enough to tell its size.}\n"
    );
    luciole::test::preview::writeFile(folder / "swap.txt", "the first file\n");
    const auto font = firstFont();
    if (font.empty()) {
      std::println("no .ttf under /usr/share/fonts: the link to a font is not checked");
    } else {
      fs::create_symlink(font, folder / "link-font");
    }
    for (const auto& [name, target] : std::vector<std::pair<std::string, std::string>>{
             {"link-text", "style.css"},    {"link-picture", "still.png"}, {"link-pdf", "paper.pdf"},
             {"link-archive", "pack.zip"},  {"link-word", "letter.docx"},  {"link-model", "cube.stl"},
             {"link-notice", "tone.dfpwm"}, {"link-sound", "tone.wav"},    {"link-key", "id_test"},
             {"link-chain", "link-text"},   {"notes.png", "notes.md"},     {"link-broken", "nowhere.txt"},
             {"link-loop", "link-loop"},    {"link-ping", "link-pong"},    {"link-pong", "link-ping"},
             {"link-folder", "folder"},     {"link-swap", "swap.txt"},     {"link-exec", "/usr/bin/true"},
             {"link-rtf", "letter.rtf"},
         }) {
      fs::create_symlink(target, folder / name);
    }
  }

  void
  until(Rig& rig, const std::function<bool()>& done, std::source_location where = std::source_location::current()) {
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (!done() && Clock::now() < deadline) {
      (void)rig.frame(kWidth, kHeight, 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!done()) {
      std::println(stderr, "no result for the wait at line {}", where.line());
    }
    TEST_CHECK(done());
    (void)rig.frame(kWidth, kHeight, 1);
  }

  luciole::ColumnPreviewStatus statusOf(const Rig& rig) {
    return rig.preview->load() != nullptr ? rig.preview->load()->status() : ColumnPreviewStatus::Still;
  }

  bool settled(const Rig& rig) {
    return rig.preview->load() == nullptr ? !rig.preview->waiting() : statusOf(rig) != ColumnPreviewStatus::Loading;
  }

  // Shows `name` and frames until its content, sentence or card has come.
  void visit(Rig& rig, std::string_view name) {
    rig.show(name);
    until(rig, [&] { return settled(rig) && (rig.shown() || rig.view->content() == nullptr); });
  }

  std::string badge(const Rig& rig) { return std::string(rig.view->statusBadge().label->text()); }
  std::string line(const Rig& rig) { return std::string(rig.view->linkLabel().text()); }

  std::string typeLabelOf(const Rig& rig, std::string_view name) {
    const auto id =
        luciole::rowOf(rig.browser.model(), luciole::Location::fromPath((rig.files.folder() / name).string()));
    TEST_CHECK(id.has_value());
    return std::string(rig.browser.model().typeLabel(*id));
  }

  std::string pathOf(const Rig& rig, std::string_view name) {
    return fs::canonical(rig.files.folder() / name).string();
  }

  // The content the target's own kind shows, the badge, the target's path and the target's own kind and facts.
  void linkShowsItsTargetsContent(Rig& rig) {
    visit(rig, "link-text");
    TEST_CHECK(rig.preview->kind() == ColumnPreviewKind::Link && !rig.preview->overlaid());
    TEST_CHECK(rig.view->nameLabel().text() == "link-text");
    TEST_CHECK(dynamic_cast<TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "style.css"));
    TEST_CHECK(rig.view->kindLabel().text() == typeLabelOf(rig, "style.css"));
    // The facts are the target's: its size is not the nine bytes of the link's own text.
    TEST_CHECK(rig.view->factsLabel().text().contains("lines") && !rig.view->factsLabel().text().starts_with("9 B"));
    TEST_CHECK(rig.preview->load()->showsText());

    visit(rig, "link-picture");
    const auto* picture = dynamic_cast<AnimatedImageView*>(rig.view->content());
    TEST_CHECK(picture != nullptr && picture->pictureShown() && !picture->playing());
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "still.png"));
    TEST_CHECK(rig.view->factsLabel().text().contains("96 × 64"));

    visit(rig, "link-pdf");
    const auto* pages = dynamic_cast<luciole::PdfPagesView*>(rig.view->content());
    TEST_CHECK(pages != nullptr && pages->layout().count() == 3);
    TEST_CHECK(pages != nullptr && says(pages->details(), "Pages") && says(pages->details(), "Page size"));
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "paper.pdf"));

    visit(rig, "link-archive");
    const auto* entries = dynamic_cast<luciole::TableView*>(rig.view->content());
    TEST_CHECK(entries != nullptr && entries->table() && entries->table()->rowCount == 5);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "pack.zip"));

    visit(rig, "link-word");
    TEST_CHECK(dynamic_cast<TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "letter.docx"));

    visit(rig, "link-model");
    const auto* mesh = dynamic_cast<MeshView*>(rig.view->content());
    TEST_CHECK(mesh != nullptr && mesh->geometry() && mesh->geometry()->triangleCount() == 4);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "cube.stl"));

    // A format that is named but not read: the target's own sentence and badge, with the link's badge in front.
    visit(rig, "link-notice");
    TEST_CHECK(statusOf(rig) == ColumnPreviewStatus::Failed && rig.view->content() == nullptr);
    TEST_CHECK(rig.view->message() == "This is a DFPWM sound file, which this build cannot play.");
    TEST_CHECK(badge(rig) == "Link · Unsupported" && line(rig) == pathOf(rig, "tone.dfpwm"));
  }

  // The badge keeps the link's word when the target says something of its own.
  void aRefusedTargetKeepsTheLinkBadge(Rig& rig) {
    visit(rig, "link-key");
    const auto* key = dynamic_cast<TextTileView*>(rig.view->content());
    TEST_CHECK(key != nullptr && key->message() == "This file holds a private key, so it is not shown.");
    TEST_CHECK(badge(rig) == "Link · Private key");
  }

  void soundPlaysWhereTheBuildPlays(Rig& rig) {
    if (!luciole::MediaPlayer::available()) {
      return;
    }
    visit(rig, "link-sound");
    TEST_CHECK(dynamic_cast<MediaView*>(rig.view->content()) != nullptr);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "tone.wav"));
  }

  // The system follows a chain to its end; the kind is the final target's.
  void aLinkToALinkShowsTheFinalTarget(Rig& rig) {
    visit(rig, "link-chain");
    TEST_CHECK(dynamic_cast<TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == pathOf(rig, "style.css"));
  }

  // The target's name and type decide, not the link's name.
  void theTargetsNameDecidesTheKind(Rig& rig) {
    visit(rig, "notes.png");
    TEST_CHECK(dynamic_cast<TextTileView*>(rig.view->content()) != nullptr);
    TEST_CHECK(rig.view->factsLabel().text().contains("line"));
  }

  // Without a file to show, the page's own card stays under the header, and a sentence says why.
  void aLinkWithNoFileKeepsItsCard(Rig& rig) {
    visit(rig, "link-broken");
    TEST_CHECK(rig.preview->overlaid() && rig.view->content() == nullptr);
    TEST_CHECK(badge(rig) == "Link" && line(rig) == "The target of this link is missing.");

    visit(rig, "link-loop");
    TEST_CHECK(rig.preview->overlaid() && badge(rig) == "Link");
    TEST_CHECK(line(rig) == "This link points back to itself, so it has no target.");

    visit(rig, "link-ping");
    TEST_CHECK(rig.preview->overlaid() && line(rig) == "This link points back to itself, so it has no target.");

    // A link to a folder is as it was: the card, with no badge and no line.
    visit(rig, "link-folder");
    TEST_CHECK(rig.preview->overlaid() && badge(rig).empty() && rig.view->linkLabel().text().empty());
    TEST_CHECK(rig.view->kindLabel().text() == "Link");

    // The next file takes the line and the badge with it.
    visit(rig, "style.css");
    TEST_CHECK(badge(rig).empty() && !rig.view->linkLabel().visible());
  }

  // A link to a file the page's own preview shows: the card is the target's, with the link's badge and target line.
  void aLinkToACardKindShowsTheTargetsCard(Rig& rig) {
    std::vector<std::pair<std::string, fs::path>> cards{
        {"link-exec", "/usr/bin/true"}, {"link-rtf", rig.files.folder() / "letter.rtf"}
    };
    const auto font = firstFont();
    if (!font.empty()) {
      cards.emplace_back("link-font", font);
    }
    for (const auto& [name, target] : cards) {
      visit(rig, name);
      // Frames after the card has come: the facts line has settled by then, whichever way the load ended.
      for (int i = 0; i < 3; ++i) {
        (void)rig.frame(kWidth, kHeight, 1);
      }
      TEST_CHECK(rig.preview->overlaid() && rig.view->content() == nullptr);
      const auto& card = rig.preview->cardEntry();
      TEST_CHECK(card.has_value());
      const auto real = fs::canonical(target);
      TEST_CHECK(
          card->name == real.filename().string() && card->location() == luciole::Location::fromPath(real.string())
      );
      TEST_CHECK(card->type == luciole::FileType::Regular && !card->symlink);
      TEST_CHECK(card->size == fs::file_size(real));
      TEST_CHECK(badge(rig) == "Link" && line(rig) == real.string());
      TEST_CHECK(rig.view->kindLabel().text() != "Link" && !rig.view->kindLabel().text().empty());
      TEST_CHECK(rig.view->factsLabel().text().starts_with(
          luciole::columnPreviewFactsText({.bytes = card->size}, luciole::TimeFormat::Hour24)
      ));
    }
    // A broken link and a link to a folder keep the link's own card.
    visit(rig, "link-broken");
    TEST_CHECK(rig.preview->overlaid() && !rig.preview->cardEntry());
    visit(rig, "link-folder");
    TEST_CHECK(rig.preview->overlaid() && !rig.preview->cardEntry());
    // The next file leaves no card entry behind.
    visit(rig, "link-rtf");
    TEST_CHECK(rig.preview->cardEntry().has_value());
    visit(rig, "style.css");
    TEST_CHECK(!rig.preview->cardEntry());
  }

  // A link the listing knows leads to a folder is no Link: the card stays at once, with no resolve and no badge.
  void aLinkToAFolderIsNotResolved(Rig& rig) {
    const auto location = luciole::Location::fromPath((rig.files.folder() / "link-folder").string());
    const auto id = [&] {
      std::optional<luciole::EntryId> found;
      for (int round = 0; round < 4000 && !found; ++round) {
        const auto row = luciole::rowOf(rig.browser.model(), location);
        if (row && rig.browser.model().entry(*row)->linksToDirectory) {
          found = row;
        }
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return found;
    }();
    TEST_CHECK(id.has_value());
    rig.show("link-folder");
    (void)rig.frame(kWidth, kHeight, 1);
    TEST_CHECK(rig.preview->kind() == ColumnPreviewKind::Still && rig.preview->overlaid());
    TEST_CHECK(rig.preview->load() == nullptr && badge(rig).empty() && rig.view->linkLabel().text().empty());
  }

  // Only a symbolic link on a plain local path is previewed as its target.
  void onlyLocalLinksAreLinks(Rig& rig) {
    const auto& model = rig.browser.model();
    const auto entryOf = [&](std::string_view name) {
      return *model.entry(*luciole::rowOf(model, luciole::Location::fromPath((rig.files.folder() / name).string())));
    };
    TEST_CHECK(luciole::previewsLinkTarget(entryOf("link-text")));
    TEST_CHECK(!luciole::previewsLinkTarget(entryOf("style.css")));
    auto remote = entryOf("link-text");
    remote.place = luciole::Location::fromUri("trash:///link-text");
    remote.name = "link-text";
    TEST_CHECK(!luciole::previewsLinkTarget(remote));
    remote.place = luciole::Location::fromUri("admin:///tmp/link-text");
    TEST_CHECK(!luciole::previewsLinkTarget(remote));
    remote.place = luciole::Location::fromUri("sftp://example.invalid/tmp/link-text");
    TEST_CHECK(!luciole::previewsLinkTarget(remote));
    // A path a mounted provider shows as a local one cannot be told from here without such a mount.
  }

  // A setting made while the link resolves is the one the target's load starts with.
  void aLoopChoiceMadeWhileResolvingIsKept(Rig& rig) {
    if (!luciole::MediaPlayer::available()) {
      return;
    }
    rig.show("link-sound");
    rig.preview->update(); // starts the load; the resolution has not been taken in
    TEST_CHECK(rig.preview->load() != nullptr && rig.preview->load()->status() == ColumnPreviewStatus::Loading);
    rig.preview->setMediaLoop(true);
    until(rig, [&] { return dynamic_cast<MediaView*>(rig.view->content()) != nullptr; });
    TEST_CHECK(dynamic_cast<MediaView*>(rig.view->content())->loop());
    rig.preview->setMediaLoop(false);
  }

  // The size control zooms what a link shows as it zooms the target.
  void theSizeControlZoomsALink(Rig& rig) {
    visit(rig, "link-text");
    const auto* tiles = dynamic_cast<TextTileView*>(rig.view->content());
    TEST_CHECK(tiles != nullptr);
    const float base = tiles->textSize();
    rig.preview->setPreviewSize(200);
    (void)rig.frame(kWidth, kHeight, 1);
    TEST_NEAR(tiles->textSize(), base * 2, 0.01F);
    visit(rig, "link-picture");
    const auto* picture = dynamic_cast<AnimatedImageView*>(rig.view->content());
    TEST_CHECK(picture != nullptr);
    TEST_NEAR(picture->image().width(), 96 * 2, 0.5F); // the target's own 96 pixels, twice
    rig.preview->setPreviewSize(100);
    (void)rig.frame(kWidth, kHeight, 1);
    TEST_NEAR(picture->image().width(), 96, 0.5F);
  }

  // A target that is another file by the time its bytes are read says so in a sentence, with no content.
  void aTargetReplacedAfterResolutionIsASentence(Rig& rig) {
    const auto target = rig.files.folder() / "swap.txt";
    rig.show("link-swap");
    (void)rig.frame(kWidth, kHeight, 1);
    // Until the text is in the view the link has resolved and read; nothing has drawn it yet.
    const auto deadline = Clock::now() + std::chrono::seconds(20);
    while (dynamic_cast<TextTileView*>(rig.view->content()) == nullptr && Clock::now() < deadline) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(dynamic_cast<TextTileView*>(rig.view->content()) != nullptr);
    luciole::test::preview::writeFile(rig.files.folder() / "swap-new.txt", "another file\n");
    fs::rename(rig.files.folder() / "swap-new.txt", target);
    until(rig, [&] { return statusOf(rig) == ColumnPreviewStatus::Failed; });
    // Either the link's check found the path changed, or the text load's own read did first; nothing else is right.
    if (rig.view->content() == nullptr) {
      TEST_CHECK(rig.view->message() == "This link's target changed while it was read. Select it again.");
    } else {
      const auto* tiles = dynamic_cast<TextTileView*>(rig.view->content());
      TEST_CHECK(tiles != nullptr && tiles->message() == "This file changed while it was read.");
    }
    TEST_CHECK(badge(rig) == "Link · File changed");
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--sheet-preview-worker") {
    return luciole::runSheetPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--document-preview-worker") {
    return luciole::runDocumentPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--mesh-preview-worker") {
    return luciole::runMeshPreviewWorker(std::span(args).subspan(1));
  }
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1));
  }
  if (!args.empty()) {
    return 2; // never run the checks again from a helper call this test does not serve
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  static const luciole::test::preview::PreviewFiles files;
  makeLinks(files.folder());
  Rig rig(*capture, files, luciole::MediaPlayer::available());
  linkShowsItsTargetsContent(rig);
  aRefusedTargetKeepsTheLinkBadge(rig);
  soundPlaysWhereTheBuildPlays(rig);
  aLinkToALinkShowsTheFinalTarget(rig);
  theTargetsNameDecidesTheKind(rig);
  aLinkWithNoFileKeepsItsCard(rig);
  aLinkToACardKindShowsTheTargetsCard(rig);
  aLinkToAFolderIsNotResolved(rig);
  onlyLocalLinksAreLinks(rig);
  aLoopChoiceMadeWhileResolvingIsKept(rig);
  theSizeControlZoomsALink(rig);
  aTargetReplacedAfterResolutionIsASentence(rig);
  std::println("column-preview-link: all checks passed");
  return 0;
}
