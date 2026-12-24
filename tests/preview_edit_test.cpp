#include "preview_edit_rig.h"

#include <string>
#include <unistd.h>

// Editing a text file in the column preview: Enable Editing, typing, Save and the bytes on disk, the reasons a file
// cannot be edited, and saves the save layer refuses.
namespace {
  using namespace luciole::test::edit;

  // A file whose text is replaced: its own line endings, byte order mark and final newline are kept.
  void testSavedBytes(::test::SceneCapture& capture) {
    const Files files;
    struct Case {
      std::string name;
      std::string bytes;
      std::string after; // after "X" is typed at the start
    };
    const std::vector<Case> cases{
        {"lf.txt", "one\ntwo\n", "Xone\ntwo\n"},
        {"crlf.txt", "one\r\ntwo\r\n", "Xone\r\ntwo\r\n"},
        {"mark.txt", "\xEF\xBB\xBFone\ntwo\n", "\xEF\xBB\xBFXone\ntwo\n"},
        {"open.txt", "one\ntwo", "Xone\ntwo"},
    };
    for (const auto& item : cases) {
      files.write(item.name, item.bytes);
    }
    Rig rig(files, capture, files.folder);
    for (const auto& item : cases) {
      rig.edit(item.name);
      rig.type("X");
      TEST_CHECK(rig.bar().unsaved && rig.bar().saveAvailable && rig.editor->unsaved());
      TEST_CHECK(files.read(item.name) == item.bytes); // only Save writes
      rig.saveKeys();
      TEST_CHECK(files.read(item.name) == item.after);
      TEST_CHECK(!rig.bar().unsaved && !rig.bar().saveAvailable && !rig.editor->unsaved());
      TEST_CHECK(rig.bar().editing && rig.codeEditor() != nullptr); // saving leaves the editor open
      // A second save of the new revision works: the identity of our own save was kept.
      (void)rig.key(XKB_KEY_End, KeyMod::Ctrl);
      rig.type("Y");
      rig.saveKeys();
      TEST_CHECK(files.read(item.name) == item.after + "Y");
      TEST_CHECK(!rig.editor->unsaved());
      TEST_CHECK(rig.bar().notice.empty());
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
      TEST_CHECK(!rig.editor->gate().editing() && rig.tiles() != nullptr);
    }
    TEST_CHECK(files.read("lf.txt") == "Xone\ntwo\nY");
    TEST_CHECK(files.read("crlf.txt") == "Xone\r\ntwo\r\nY");
    TEST_CHECK(files.read("mark.txt") == "\xEF\xBB\xBFXone\ntwo\nY");
    TEST_CHECK(files.read("open.txt") == "Xone\ntwoY");
    TEST_CHECK(rig.asks == 0);
  }

  // The bar's Save button writes too, and the file's facts arriving from the listing after our own save do not
  // restart the preview or say the file changed.
  void testSaveButtonAndOwnSave(::test::SceneCapture& capture) {
    const Files files;
    files.write("notes.md", "# Notes\n\nSome text.\n");
    Rig rig(files, capture, files.folder);
    rig.edit("notes.md");
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-editing.png");
    auto* view = rig.codeEditor();
    rig.type("Hi ");
    rig.idle(); // the buttons' state changes fade in
    keepForViewing(rig.pixels, "preview-edit-unsaved.png");
    rig.click(rig.slot().saveButton());
    TEST_CHECK(rig.editor->textFocused()); // the keyboard goes back to the editor
    rig.frames([&] { return !rig.editor->saving(); });
    TEST_CHECK(files.read("notes.md") == "Hi # Notes\n\nSome text.\n");
    const auto rows = rig.browser.model().snapshot().generation;
    rig.frames([&] { return rig.browser.model().snapshot().generation != rows; }); // the listing sees the save
    for (int i = 0; i < 10; ++i) {
      rig.frame();
    }
    TEST_CHECK(rig.codeEditor() == view);
    TEST_CHECK(rig.bar().notice.empty());
    TEST_CHECK(rig.preview->loadsStarted() == 1);
    TEST_CHECK(rig.slot().factsLabel().text().starts_with("23 bytes")); // the facts follow the listing
    // The save replaced the file; the list's model moved the cursor to the new entry itself, so nothing was put back.
    const auto cursor = luciole::workbenchFeed(rig.browser).cursor;
    TEST_CHECK(rig.reveals == 0 && cursor && cursor->location.basename() == "notes.md");
    TEST_CHECK(rig.browser.model().selection().selected.size() == 1);
  }

  // A file that was opened and not changed, or changed back, is never written.
  void testUnchangedNeverWritten(::test::SceneCapture& capture) {
    const Files files;
    const auto path = files.write("keep.txt", "same\n");
    const auto before = revisionOf(path);
    Rig rig(files, capture, files.folder);
    rig.edit("keep.txt");
    (void)rig.key('s', KeyMod::Ctrl);
    rig.click(rig.slot().saveButton()); // disabled: nothing to save
    rig.click(*rig.codeEditor());       // back into the text
    rig.type("x");
    TEST_CHECK(rig.bar().unsaved && rig.bar().saveAvailable);
    TEST_CHECK(rig.key('z', KeyMod::Ctrl));
    TEST_CHECK(!rig.bar().unsaved && !rig.bar().saveAvailable);
    rig.type("y");
    TEST_CHECK(rig.key('z', KeyMod::Ctrl)); // undone back to the text as read
    TEST_CHECK(!rig.editor->unsaved());
    (void)rig.key('s', KeyMod::Ctrl);
    rig.key(XKB_KEY_Escape);
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.asks == 0);
    TEST_CHECK(revisionOf(path) == before);
  }

  // Mixed line endings: a notice says which one a save writes, and the save writes it throughout.
  void testMixedEndings(::test::SceneCapture& capture) {
    const Files files;
    files.write("mixed.txt", "a\r\nb\r\nc\nd\r\n");
    Rig rig(files, capture, files.folder);
    rig.edit("mixed.txt");
    TEST_CHECK(rig.bar().notice.contains("CRLF"));
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-mixed.png");
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("mixed.txt") == "Xa\r\nb\r\nc\r\nd\r\n");
    TEST_CHECK(rig.bar().notice.empty());
  }

  // Each reason a file cannot be edited, as the disabled button's tooltip.
  void testDisabledReasons(::test::SceneCapture& capture) {
    const Files files;
    std::string big(luciole::editing::kEditByteLimit + 10, 'a');
    for (std::size_t at = 80; at < big.size(); at += 80) {
      big[at] = '\n';
    }
    files.write("big.txt", big);
    files.write("long.txt", "short\n" + std::string((16 * 1024) + 1, 'x') + "\n");
    files.write("secret.txt", "-----BEGIN PRIVATE KEY-----\nMIIB\n-----END PRIVATE KEY-----\n");
    files.write("locked.txt", "text\n", 0444);
    const auto first = files.write("linked.txt", "text\n");
    fs::create_hard_link(first, files.folder / "other-name.txt");
    files.write("fine.txt", "text\n");
    files.write("table.csv", "a,b\n1,2\n");
    fs::create_symlink("fine.txt", files.folder / "link-to-text");
    fs::create_symlink("table.csv", files.folder / "link-to-table");
    Rig rig(files, capture, files.folder);
    const auto reason = [&](std::string_view name, std::string_view words) {
      rig.visit(name);
      TEST_CHECK(!rig.bar().enableAvailable && !rig.slot().enableEditingButton().enabled());
      TEST_CHECK(rig.bar().reason.contains(words));
      // The reason is also a sentence under the buttons, not only the button's tooltip.
      TEST_CHECK(rig.bar().notice == rig.bar().reason && rig.slot().noticeLabel().text() == rig.bar().reason);
      if (!rig.bar().reason.contains(words)) {
        std::println("{}: {}", name, rig.bar().reason);
      }
      rig.click(rig.slot().enableEditingButton());
      TEST_CHECK(!rig.editor->gate().editing() && rig.codeEditor() == nullptr);
    };
    reason("big.txt", "larger than 1 MiB");
    reason("long.txt", "longer than 16 KiB");
    reason("secret.txt", "private key");
    reason("locked.txt", "read-only");
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-disabled.png");
    reason("linked.txt", "hard links");
    // Through a link the target is shown, and its sentence says to open the target to edit.
    reason("link-to-text", "This is a link: open its target to edit it.");
    TEST_CHECK(rig.bar().reason == "This is a link: open its target to edit it.");
    rig.select("link-to-table");
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.bar().shown && !rig.bar().reason.empty(); });
    TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason == "This is a link: open its target to edit it.");
    rig.visit("fine.txt");
    TEST_CHECK(rig.bar().enableAvailable && rig.bar().reason.empty() && rig.bar().notice.empty());
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-offered.png");
  }

  // A file shown through another encoding is offered for editing as it is shown, however the encoding was chosen, and
  // switching the encoding back offers it as UTF-8 again.
  void testShownEncodingIsEdited(::test::SceneCapture& capture) {
    const Files files;
    files.write("utf8.txt", "caf\xC3\xA9\n");
    Rig rig(files, capture, files.folder);
    rig.visit("utf8.txt");
    TEST_CHECK(rig.bar().enableAvailable);
    rig.slot().encodingRow().onChosen("WINDOWS-1252");
    rig.frames([&] { return rig.slot().encodingRow().encoding().chosen == "WINDOWS-1252" && rig.offered(); });
    TEST_CHECK(rig.bar().enableAvailable && rig.slot().enableEditingButton().enabled() && rig.bar().reason.empty());
    rig.slot().encodingRow().onChosen("UTF-8");
    rig.frames([&] { return rig.slot().encodingRow().encoding().chosen == "UTF-8" && rig.bar().enableAvailable; });
    TEST_CHECK(rig.bar().reason.empty());
  }

  // UTF-16 text is offered for editing.
  void testUnicodeFormsAreEdited(::test::SceneCapture& capture) {
    const Files files;
    files.write("wide.txt", std::string("\xFF\xFEh\0i\0\n\0", 8));
    Rig rig(files, capture, files.folder);
    rig.visit("wide.txt");
    TEST_CHECK(rig.bar().enableAvailable && rig.bar().reason.empty() && rig.bar().notice.empty());
  }

  void testReadOnlyFolderReason(::test::SceneCapture& capture) {
    const Files files;
    files.write("shut/inside.txt", "text\n");
    TEST_CHECK(::chmod((files.folder / "shut").c_str(), 0555) == 0);
    {
      Rig rig(files, capture, files.folder / "shut");
      rig.visit("inside.txt");
      TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason.contains("folder"));
    }
    TEST_CHECK(::chmod((files.folder / "shut").c_str(), 0755) == 0);
  }

  // Saves the save layer refuses: the sentence shows in the bar and the text is kept for another try.
  void testRefusedSaves(::test::SceneCapture& capture) {
    const Files files;
    files.write("box/a.txt", "alpha\n");
    files.write("box/b.txt", "beta\n");
    files.write("box/c.txt", "gamma\n");
    const auto box = files.folder / "box";
    Rig rig(files, capture, box);

    rig.edit("a.txt");
    rig.type("1");
    TEST_CHECK(::chmod(box.c_str(), 0555) == 0);
    rig.saveKeys();
    TEST_CHECK(::chmod(box.c_str(), 0755) == 0);
    TEST_CHECK(rig.bar().notice.contains("read-only") && rig.bar().unsaved && rig.editor->unsaved());
    TEST_CHECK(files.read("box/a.txt") == "alpha\n");
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-refused.png");
    rig.saveKeys(); // the folder is writable again: the kept text saves
    TEST_CHECK(files.read("box/a.txt") == "1alpha\n" && !rig.editor->unsaved());

    rig.type("2");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    files.write("box/a.txt", "written elsewhere\n");
    rig.frames([&] { return rig.bar().notice.contains("changed on disk"); }); // seen by the listing
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.contains("changed on disk") && rig.editor->unsaved());
    TEST_CHECK(files.read("box/a.txt") == "written elsewhere\n");
    rig.key(XKB_KEY_Escape);
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerNo();
    rig.frames([&] { return rig.offered(); });

    rig.edit("b.txt");
    rig.type("3");
    fs::create_hard_link(box / "b.txt", box / "b-link.txt");
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.contains("hard links") && rig.editor->unsaved());
    TEST_CHECK(files.read("box/b.txt") == "beta\n");
  }

  // The listing lists the first of two quick saves when the second is done: the bar says nothing of another program,
  // and the next save works. A change by another program after that is still told, and nothing is written over it.
  void testLateListingOfAnEarlierSave(::test::SceneCapture& capture) {
    const Files files;
    const auto path = files.write("a.txt", "one\n");
    Rig rig(files, capture, files.folder);
    rig.edit("a.txt");
    const auto location = luciole::Location::fromPath(path.native());
    auto late = *rig.browser.model().entry(rig.browser.model().rows().front());
    TEST_CHECK(late.name == "a.txt");
    // Without frames between them, so the columns look nothing up.
    const auto typeAndSave = [&](char c) {
      const auto code = static_cast<std::uint32_t>(static_cast<unsigned char>(c));
      TEST_CHECK(rig.editor->key({.sym = code, .utf32 = code, .modifiers = 0, .pressed = true, .preedit = false}));
      TEST_CHECK(
          rig.editor->key({.sym = 's', .utf32 = 's', .modifiers = KeyMod::Ctrl, .pressed = true, .preedit = false})
      );
      rig.until([&] { return !rig.editor->saving(); });
    };
    typeAndSave('X');
    const auto first = revisionOf(path);
    typeAndSave('Y');
    TEST_CHECK(files.read("a.txt") == "XYone\n");
    late.size = static_cast<std::uint64_t>(first.size);
    late.modifiedSeconds = static_cast<std::uint64_t>(first.modified.tv_sec);
    late.tags.inode = first.inode;
    late.tags.etagSeconds = static_cast<std::uint64_t>(first.modified.tv_sec);
    late.tags.etagNanoseconds = static_cast<std::uint32_t>(first.modified.tv_nsec);
    const int asked = rig.frameRequests;
    for (int round = 0; round < 100; ++round) {
      TEST_CHECK(!rig.editor->follow(location, &late, true, false));
      TEST_CHECK(rig.bar().notice.empty());
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(rig.frameRequests > asked); // the frame that takes in what the look at the file found
    rig.type("Z");
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "XYZone\n" && rig.bar().notice.empty());

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    files.write("a.txt", "ZYXeno\n"); // the same size, in the second of the save as a rule
    rig.frames([&] { return rig.bar().notice.contains("changed on disk"); });
    rig.type("1");
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.contains("changed on disk") && rig.editor->unsaved());
    TEST_CHECK(files.read("a.txt") == "ZYXeno\n");
  }

  // The editor's text follows the size control: a larger step makes every line taller, a smaller one shorter.
  void testTextSizeFollowsSizeControl(::test::SceneCapture& capture) {
    const Files files;
    std::string lines;
    for (int i = 0; i < 300; ++i) {
      lines += "line " + std::to_string(i) + "\n";
    }
    files.write("long.txt", lines);
    Rig rig(files, capture, files.folder);
    rig.edit("long.txt");
    const float base = rig.codeEditor()->maxScrollY();
    TEST_CHECK(base > 0);
    rig.preview->setPreviewSize(200);
    rig.frames([&] { return rig.codeEditor()->maxScrollY() > base * 1.5F && rig.codeEditor()->settled(); });
    const float large = rig.codeEditor()->maxScrollY();
    rig.preview->setPreviewSize(70);
    rig.frames([&] { return rig.codeEditor()->maxScrollY() < base * 0.9F && rig.codeEditor()->settled(); });
    TEST_CHECK(rig.codeEditor()->maxScrollY() < base && base < large);
    TEST_CHECK(!rig.editor->unsaved() && rig.asks == 0); // the size is no edit
  }
} // namespace

int main() {
  if (::geteuid() == 0) {
    return 77; // root writes read-only files and folders, so those refusals cannot be shown
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  testSavedBytes(*capture);
  testSaveButtonAndOwnSave(*capture);
  testUnchangedNeverWritten(*capture);
  testMixedEndings(*capture);
  testDisabledReasons(*capture);
  testShownEncodingIsEdited(*capture);
  testUnicodeFormsAreEdited(*capture);
  testReadOnlyFolderReason(*capture);
  testRefusedSaves(*capture);
  testLateListingOfAnEarlierSave(*capture);
  testTextSizeFollowsSizeControl(*capture);
  std::println("preview-edit: all checks passed");
  return 0;
}
