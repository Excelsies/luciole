#include "app/page/workbench_session.h"
#include "fs/recent_files.h"
#include "preview_edit_rig.h"
#include "thumbnails/thumbnail_worker.h"
#include "ui/controls/table_view.h"

#include <filesystem>
#include <format>
#include <glib.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// The Workbench in Recent: each item stands for a file kept elsewhere, and everything the Workbench does with an
// item (the feed, the preview, the columns ahead, opening and editing) is done to that file. The list holds items
// built by the test the way the Recent provider is expected to list them, over private files; the real recent list is
// never read or written.
namespace {
  using namespace luciole::test::edit;
  using luciole::DirectoryEntry;
  using luciole::EntryId;
  using luciole::Location;
  using luciole::TableEdit;
  using luciole::TableView;

  struct Item {
    std::string relative;
    bool folder = false;
  };

  struct Folder {
    Files files;
    fs::path idle = files.temp.path() / "idle";
    Folder() {
      fs::create_directories(idle);
      files.write("report.txt", "hello\n");
      files.write("other.txt", "second\n");
      files.write("data.csv", "name,size\nalpha,1\nbeta,2\n");
      files.write("sub/inner.txt", "inner\n");
    }
    Location at(const std::string& relative) const { return Location::fromPath((files.folder / relative).native()); }
  };

  DirectoryEntry recentItem(const fs::path& path, bool folder, EntryId id) {
    struct stat info{};
    TEST_CHECK(::stat(path.c_str(), &info) == 0);
    DirectoryEntry entry{
        .id = id,
        .place = Location::fromUri(std::format("recent:///r{}", id)),
        .name = std::format("r{}", id),
        .type = folder ? luciole::FileType::Directory : luciole::FileType::Regular,
        .size = folder ? std::nullopt : std::optional(static_cast<std::uint64_t>(info.st_size)),
        .modifiedSeconds = static_cast<std::uint64_t>(info.st_mtim.tv_sec),
    };
    if (!folder) {
      const luciole::GString guessed(g_content_type_guess(path.filename().c_str(), nullptr, 0, nullptr));
      const luciole::GString mime(guessed ? g_content_type_get_mime_type(guessed.get()) : nullptr);
      entry.contentType = std::string(mime ? mime.get() : "");
    }
    // The provider names the file by its own filesystem: "recent:", with the file's own number.
    entry.setIdentity(
        luciole::FileIdentity{
            .filesystem = "recent:",
            .file =
                std::format("l{}:{}", static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino))
        }
    );
    entry.setShortcutTarget(Location::fromPath(path.native()));
    return entry;
  }

  DirectoryEntry recentItem(const Folder& folder, const Item& item, EntryId id) {
    return recentItem(folder.files.folder / item.relative, item.folder, id);
  }

  // The page's list now shows Recent with `items`, numbered from `first`: the way a listing of the provider is expected
  // to publish them.
  void listRecent(Rig& rig, std::vector<DirectoryEntry> entries) {
    // The rig's own listing is of another folder: stopped, it publishes no more (a late answer to the metadata the
    // model asks for would replace the items listed here).
    rig.browser.stop();
    luciole::DirectorySnapshot data{
        .generation = rig.browser.model().snapshot().generation + 1,
        .location = Location::recent(),
        .status = luciole::DirectoryStatus::Ready,
        .entries = {},
        .error = {},
        .monitorError = {}
    };
    data.entries = std::move(entries);
    rig.browser.model().applySnapshot(std::move(data));
  }

  void listRecent(Rig& rig, const Folder& folder, const std::vector<Item>& items, EntryId first) {
    std::vector<DirectoryEntry> entries;
    entries.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
      entries.push_back(recentItem(folder, items[i], first + i));
    }
    listRecent(rig, std::move(entries));
  }

  const std::vector<Item> kItems{{"report.txt"}, {"data.csv"}, {"sub", true}, {"other.txt"}};

  void choose(Rig& rig, EntryId id) { TEST_CHECK(rig.browser.model().select(id)); }

  // The item is the cursor, the dwell has passed and the file's text shows with its edit bar.
  void visitText(Rig& rig, EntryId id, const std::string& name) {
    choose(rig, id);
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.slot().nameLabel().text() == name);
  }

  void editText(Rig& rig, EntryId id, const std::string& name) {
    visitText(rig, id, name);
    TEST_CHECK(rig.bar().enableAvailable);
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.codeEditor() != nullptr && rig.editor->textFocused() && rig.codeEditor()->settled(); });
  }

  TableView* table(const Rig& rig) { return dynamic_cast<TableView*>(rig.slot().content()); }

  // The feed, the row lookup and the stand-in of an item are the file's, and a folder item is the folder's.
  void theWorkbenchSeesTheFile(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    auto& model = rig.browser.model();
    choose(rig, 10);
    auto feed = luciole::workbenchFeed(rig.browser);
    TEST_CHECK(feed.folder == Location::recent());
    TEST_CHECK(feed.cursor && feed.cursor->location == folder.at("report.txt") && !feed.cursor->folder);
    choose(rig, 12);
    feed = luciole::workbenchFeed(rig.browser);
    TEST_CHECK(feed.cursor && feed.cursor->location == folder.at("sub") && feed.cursor->folder);
    // A row is found by its file as by its own address.
    TEST_CHECK(luciole::rowOf(model, folder.at("data.csv")) == std::optional<EntryId>(11));
    TEST_CHECK(luciole::rowOf(model, Location::fromUri("recent:///r11")) == std::optional<EntryId>(11));
    TEST_CHECK(!luciole::rowOf(model, folder.at("missing.txt")));
    // The entry a preview shows is the file's: its own place, name and facts.
    const auto previewed =
        luciole::previewedEntry(rig.session->lookahead(), model, {.file = folder.at("report.txt"), .slot = 0});
    TEST_CHECK(previewed && previewed->entry.location() == folder.at("report.txt"));
    TEST_CHECK(previewed->entry.name == "report.txt" && !previewed->entry.recentTarget());
    TEST_CHECK(previewed->entry.type == luciole::FileType::Regular && previewed->entry.size == 6);
    TEST_CHECK(!previewed->typeLabel.empty());
    // A cursor taken away by a new listing comes back to the item of the same file.
    listRecent(rig, folder, kItems, 30);
    TEST_CHECK(!model.selection().focused);
    TEST_CHECK(luciole::restoreCursor(model, folder.at("data.csv")));
    TEST_CHECK(model.selection().focused == std::optional<EntryId>(31) && model.selection().selected.contains(31));
    // The list scrolls to an item by its position among the rows: folders first, then by name (r30, r31, r33).
    TEST_CHECK(luciole::rowIndexOf(model, folder.at("sub")) == std::optional<std::size_t>(0));
    TEST_CHECK(luciole::rowIndexOf(model, folder.at("report.txt")) == std::optional<std::size_t>(1));
    TEST_CHECK(luciole::rowIndexOf(model, folder.at("data.csv")) == std::optional<std::size_t>(2));
    TEST_CHECK(luciole::rowIndexOf(model, Location::fromUri("recent:///r33")) == std::optional<std::size_t>(3));
    TEST_CHECK(!luciole::rowIndexOf(model, folder.at("missing.txt")));
  }

  // A file item previews as the file shows, a folder item lists the folder ahead, and neither is measured.
  void aFileAndAFolderShowAhead(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    visitText(rig, 10, "report.txt");
    TEST_CHECK(rig.slot().factsLabel().text().starts_with("6 bytes"));
    choose(rig, 12);
    rig.frames([&] {
      return rig.session->lookahead().count() == 1
          && rig.session->lookahead().location(0) == folder.at("sub")
          && rig.session->lookahead().model(0).snapshot().status == luciole::DirectoryStatus::Ready;
    });
    TEST_CHECK(rig.session->lookahead().model(0).rows().size() == 1);
    rig.frames([&] {
      const auto snapshot = rig.session->model().snapshot();
      return snapshot && snapshot->notMeasured;
    });
    TEST_CHECK(rig.session->model().snapshot()->location == Location::recent());
  }

  // A text file edited from Recent: the bytes on disk, the row, and the cursor after the list is made again.
  void aTextFileIsEditedAndSaved(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    editText(rig, 10, "report.txt");
    rig.type("X");
    TEST_CHECK(folder.files.read("report.txt") == "hello\n"); // only Save writes
    rig.saveKeys();
    TEST_CHECK(folder.files.read("report.txt") == "Xhello\n");
    TEST_CHECK(!rig.editor->unsaved() && rig.bar().notice.empty());
    auto& model = rig.browser.model();
    TEST_CHECK(model.selection().focused == std::optional<EntryId>(10) && model.selection().selected.contains(10));
    // The provider lists the saved file again under a new item: the cursor goes back to it and the edit goes on.
    listRecent(rig, folder, kItems, 40);
    rig.frames([&] { return model.selection().focused.has_value(); });
    TEST_CHECK(model.selection().focused == std::optional<EntryId>(40) && model.selection().selected.contains(40));
    for (int i = 0; i < 10; ++i) {
      rig.frame();
    }
    TEST_CHECK(rig.codeEditor() != nullptr && rig.bar().editing && rig.bar().notice.empty());
    rig.type("Y");
    rig.saveKeys();
    TEST_CHECK(folder.files.read("report.txt") == "XYhello\n" && rig.asks == 0);
  }

  // A table file edited from Recent: a cell, Save, and the bytes.
  void aTableIsEditedAndSaved(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    choose(rig, 11);
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return table(rig) != nullptr && table(rig)->table() != nullptr && rig.bar().enableAvailable; });
    TEST_CHECK(rig.slot().nameLabel().text() == "data.csv");
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return table(rig) != nullptr && table(rig)->editable() && rig.editor->textFocused(); });
    table(rig)->select({.row = 0, .column = 1});
    rig.frame();
    rig.type("9");
    TEST_CHECK(rig.key(XKB_KEY_Return));
    rig.saveKeys();
    TEST_CHECK(folder.files.read("data.csv") == "name,size\nalpha,9\nbeta,2\n");
    TEST_CHECK(rig.browser.model().selection().focused == std::optional<EntryId>(11));
    TEST_CHECK(!rig.editor->unsaved() && rig.asks == 0);
  }

  // Leaving an item whose file has unsaved edits asks first, whether the cursor moves or the page is left.
  void leavingAnEditedItemAsks(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    editText(rig, 10, "report.txt");
    rig.type("1");
    choose(rig, 13);
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.asks == 1 && rig.question->name == "report.txt");
    TEST_CHECK(rig.codeEditor() != nullptr && rig.slot().nameLabel().text() == "report.txt"); // held until answered
    rig.answerSave();
    TEST_CHECK(folder.files.read("report.txt") == "1hello\n" && !rig.editor->gate().editing());
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.slot().nameLabel().text() == "other.txt");
    int resumed = 0;
    editText(rig, 10, "report.txt");
    rig.type("2");
    TEST_CHECK(!rig.editor->leave([&] { ++resumed; }));
    rig.frames([&] { return rig.question.has_value(); });
    rig.chooseNo();
    TEST_CHECK(resumed == 1 && folder.files.read("report.txt") == "1hello\n");
  }

  // The files the shared recent list holds at `list`, built from the file addresses the way the provider is expected to
  // list them: one item for each.
  std::vector<DirectoryEntry> itemsOf(const fs::path& list, EntryId first) {
    const std::unique_ptr<GBookmarkFile, decltype(&g_bookmark_file_free)> bookmarks(
        g_bookmark_file_new(), g_bookmark_file_free
    );
    TEST_CHECK(g_bookmark_file_load_from_file(bookmarks.get(), list.c_str(), nullptr));
    gsize count = 0;
    const std::unique_ptr<gchar*, decltype(&g_strfreev)> uris(
        g_bookmark_file_get_uris(bookmarks.get(), &count), g_strfreev
    );
    std::vector<DirectoryEntry> entries;
    for (gsize i = 0; i < count; ++i) {
      const luciole::GString path(g_filename_from_uri(uris.get()[i], nullptr, nullptr));
      TEST_CHECK(path != nullptr);
      entries.push_back(recentItem(path.get(), false, first + i));
    }
    return entries;
  }

  // A file the shared recent list was told of, through the real RecentFiles over a private list file: the Workbench
  // lists it, previews it as the file, and an edit saved from there changes the file on disk. The user's real recent
  // list is never read or written. A file listed twice is found at its first row.
  void aRecordedFileIsTheWorkbenchsFile(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    const auto list = folder.files.temp.path() / "recently-used.xbel";
    {
      luciole::RecentFiles recent(list);
      recent.recordUse(folder.at("report.txt"), "text/plain");
      rig.frames([&] { return !recent.busy(); });
    }
    TEST_CHECK(fs::exists(list));
    auto entries = itemsOf(list, 10);
    TEST_CHECK(
        entries.size() == 1 && entries[0].recentTarget() && *entries[0].recentTarget() == folder.at("report.txt")
    );
    // The same file under a second item: the first row answers for it.
    auto twice = entries;
    twice.push_back(recentItem(folder.files.folder / "report.txt", false, 11));
    listRecent(rig, twice);
    TEST_CHECK(luciole::rowOf(rig.browser.model(), folder.at("report.txt")) == std::optional<EntryId>(10));
    listRecent(rig, entries);
    editText(rig, 10, "report.txt");
    rig.type("Z");
    rig.saveKeys();
    TEST_CHECK(folder.files.read("report.txt") == "Zhello\n");
  }

  // Recent does not watch its files: a save of one lists Recent anew, so the item shows the file as saved.
  void aSavedItemIsListedAnew(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    listRecent(rig, folder, kItems, 10);
    TEST_CHECK(luciole::listsRecentFile(rig.browser.model(), folder.at("report.txt")));
    TEST_CHECK(!luciole::listsRecentFile(rig.browser.model(), folder.at("missing.txt")));
    editText(rig, 10, "report.txt");
    TEST_CHECK(rig.refreshes == 0);
    rig.type("Z");
    rig.saveKeys();
    TEST_CHECK(folder.files.read("report.txt") == "Zhello\n" && rig.refreshes == 1);
  }

  // A still picture in Recent shows as it does in its own folder, not as a read error.
  void aPictureInRecentShows(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    const auto path = folder.files.write("pic.png", "");
    ::test::GlPixels pixels{.width = 8, .height = 8, .rgba = std::vector<std::uint8_t>(8 * 8 * 4, 200)};
    TEST_CHECK(::test::writePng(pixels, path));
    listRecent(rig, {recentItem(path, false, 10)});
    choose(rig, 10);
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] {
      const auto* load = rig.preview->load();
      return rig.slot().messageShown() || (load != nullptr && load->status() == luciole::ColumnPreviewStatus::Shown);
    });
    TEST_CHECK(!rig.slot().messageShown());
    TEST_CHECK(rig.preview->load() != nullptr && rig.preview->load()->status() == luciole::ColumnPreviewStatus::Shown);
  }

  // The folder `folder` lists `names` as plain entries, as a listing of that folder publishes them.
  void
  listFolder(Rig& rig, const Folder& folder, const std::vector<std::string>& names, luciole::DirectoryStatus status) {
    luciole::DirectorySnapshot data{
        .generation = rig.browser.model().snapshot().generation + 1,
        .location = folder.at(""),
        .status = status,
        .entries = {},
        .error = {},
        .monitorError = {}
    };
    std::vector<DirectoryEntry> entries;
    EntryId id = 100;
    entries.reserve(names.size());
    for (const auto& name : names) {
      entries.push_back(
          {.id = id++,
           .place = folder.at(name),
           .name = name,
           .type = luciole::FileType::Regular,
           .size = 1,
           .modifiedSeconds = 1}
      );
    }
    data.entries = std::move(entries);
    rig.browser.model().applySnapshot(std::move(data));
  }

  // The scroll that follows a save waits for the next listing of the folder it was asked in, once.
  void aPendingScrollFollowsItsFolder(::test::SceneCapture& capture) {
    const Folder folder;
    Rig rig(folder.files, capture, folder.idle);
    auto& model = rig.browser.model();
    luciole::PendingScroll scroll;
    TEST_CHECK(!scroll.take(model));
    listRecent(rig, folder, kItems, 10);
    // Nothing is due in the listing it was recorded in.
    scroll.record(model, folder.at("data.csv"));
    TEST_CHECK(!scroll.take(model) && scroll.pending());
    // A listing that is still loading keeps it.
    listRecent(rig, folder, kItems, 20);
    luciole::DirectorySnapshot loading{
        .generation = model.snapshot().generation + 1,
        .location = Location::recent(),
        .status = luciole::DirectoryStatus::Loading,
        .entries = {},
        .error = {},
        .monitorError = {}
    };
    model.applySnapshot(std::move(loading));
    TEST_CHECK(!scroll.take(model) && scroll.pending());
    // The next ready listing of Recent gives the row's position once; the folders sort first, then r20, r21, r23.
    listRecent(rig, folder, kItems, 30);
    TEST_CHECK(scroll.take(model) == std::optional<std::size_t>(2));
    TEST_CHECK(!scroll.pending() && !scroll.take(model));
    // A second record replaces the first.
    scroll.record(model, folder.at("report.txt"));
    scroll.record(model, folder.at("other.txt"));
    listRecent(rig, folder, kItems, 40);
    TEST_CHECK(scroll.take(model) == std::optional<std::size_t>(3));
    // The file's own folder, opened before Recent was listed again, drops it and scrolls nothing.
    scroll.record(model, folder.at("report.txt"));
    listFolder(rig, folder, {"report.txt", "other.txt"}, luciole::DirectoryStatus::Ready);
    TEST_CHECK(!scroll.take(model) && !scroll.pending());
    listRecent(rig, folder, kItems, 50);
    TEST_CHECK(!scroll.take(model));
    // A row the listing no longer holds yields nothing and clears the target.
    scroll.record(model, folder.at("missing.txt"));
    listRecent(rig, folder, kItems, 60);
    TEST_CHECK(!scroll.take(model) && !scroll.pending());
  }
} // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (!args.empty() && args.front() == "--thumbnail-worker") {
    return luciole::runThumbnailWorker(std::span(args).subspan(1)); // the decoder helper of a picture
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
  theWorkbenchSeesTheFile(*capture);
  aFileAndAFolderShowAhead(*capture);
  aTextFileIsEditedAndSaved(*capture);
  aTableIsEditedAndSaved(*capture);
  leavingAnEditedItemAsks(*capture);
  aRecordedFileIsTheWorkbenchsFile(*capture);
  aPictureInRecentShows(*capture);
  aSavedItemIsListedAnew(*capture);
  aPendingScrollFollowsItsFolder(*capture);
  std::println("workbench-recent: all checks passed");
  return 0;
}
