#include "browser/browser_controller.h"
#include "garden_rig.h"

#include <chrono>
#include <format>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

// The keys on the way from one text to another: the file that is gone to may not be listed, not be there or come too
// late, and the user may close the editor meanwhile.
namespace {
  using namespace luciole;
  using namespace luciole::test;

  // A file that the list does not show now.
  void goesToAFileThatIsFilteredOut(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.key('f', kCtrl);
    rig.type("bed");
    rig.until([&] { return rig.model().rows().size() == 1; });
    rig.frames(300ms);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("x");
    same(rig.saved("plant.rs"), "// here\npub fn xwater() {}\n");
    TEST_CHECK(rig.context().browser().searchQuery().empty() && rig.cursorAt() == "plant.rs" && files.untouched());
    // One that stays hidden: the text is not left for it.
    AppFiles::put(files.folder / ".hidden", "bed.rs\n");
    rig.frames(300ms);
    rig.back();
    rig.until([&] { return !rig.bar().notice.empty(); });
    same(rig.bar().notice, "bed.rs is hidden, and the list does not show hidden files. You are still in plant.rs.");
    rig.until([&] { return rig.edits("plant.rs"); });
  }

  // A backup is one of the files that the list shows, or is not.
  void goesToABackup(const LateEngine& /*engine*/) {
    for (const bool shown : {true, false}) {
      const Garden files;
      files.write("bed.rs~", kBed);
      Rig rig(files);
      rig.edit("bed.rs~");
      rig.key(XKB_KEY_F12);
      rig.until([&] { return rig.edits("plant.rs"); });
      if (!shown) {
        rig.context().browser().setShowBackups(false);
        rig.frames(300ms);
      }
      rig.back();
      if (shown) {
        rig.until([&] { return rig.edits("bed.rs~"); });
      } else {
        rig.until([&] { return !rig.bar().notice.empty(); });
        TEST_CHECK(rig.bar().notice.contains("bed.rs~ ") && rig.shownName() == "plant.rs");
      }
    }
  }

  // Its folder is shown, and it is not there any more.
  void saysThatAFileIsMissing(const LateEngine& engine) {
    const Garden files;
    files.write("bed.rs", "soil();\n");
    files.write("shed/soil.rs", "pub fn soil() {}\n");
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(300, 300, 1);
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
    fs::remove(files.folder / "shed/soil.rs");
    engine.delay(0, 0, 1);
    rig.until([&] {
      return AppRig::find<Label>(
                 rig.page().root(), [](const Label& each) { return each.text() == "The list does not show soil.rs."; }
             )
          != nullptr;
    });
    TEST_CHECK(!rig.page().hasKeys());
  }

  // Its folder is opened a while after the user asked for the file, as the first row in view has to be read before.
  // Until then the list says nothing about that file.
  void waitsForTheFolderOfAFile(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("bed.rs", "soil();\n");
    files.write("shed/soil.rs", "pub fn soil() {}\n");
    Rig rig(files);
    rig.edit("bed.rs");
    constexpr std::size_t kSeeds = 3000; // so many that they are not all read
    for (std::size_t i = 0; i < kSeeds; ++i) {
      files.write(std::format("seeds{:04}.txt", i), "");
    }
    rig.until([&] {
      return rig.model().rows().size() > kSeeds && rig.model().snapshot().status == DirectoryStatus::Ready;
    });
    rig.until([&] { return rig.edits("bed.rs"); });
    bool waited = false;
    auto& browser = rig.context().browser();
    browser.setCaptureViewport([&] {
      const std::array last{rig.model().rows().back()};
      waited = waited || rig.model().metadataPending(last);
      return BrowseViewport{.first = last.front()};
    });
    rig.key(XKB_KEY_F12);
    rig.until([&] { return rig.edits("soil.rs"); });
    browser.setCaptureViewport({});
    TEST_CHECK(waited && rig.bar().notice.empty());
  }

  // The other file comes after what was typed for it was given up. The bar still says so then.
  void saysWhatWasLost(const LateEngine& engine) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    engine.delay(300, 300, 1);
    rig.key(XKB_KEY_F12);
    rig.type("a");
    rig.until([&] { return rig.editor() == nullptr && !rig.page().popup(); });
    engine.delay(11'000, 11'000, 1); // more than the letter waits
    rig.until([&] { return rig.bar().notice == kGivenUp; });
    TEST_CHECK(!rig.bar().editing);
    engine.delay(0, 0, 1);
    rig.until([&] { return rig.edits("plant.rs"); });
    same(rig.bar().notice, kGivenUp);
    rig.type("b");
    const auto without = [](std::string text) { // the letter typed after that
      std::erase_if(text, [](char each) { return each == 'b'; });
      return text;
    };
    same(without(rig.saved("plant.rs")), without(std::string(kPlant)));
    TEST_CHECK(files.read("bed.rs") == kBed);
  }

  // The bar says that the text is still the one before, until the user stops typing for the other.
  void saysWhereTheUserIs(const LateEngine& /*engine*/) {
    const Garden files;
    // Permission bits do not stop the superuser, for whom a second name keeps the file from being edited.
    const bool locks = ::geteuid() != 0;
    if (locks) {
      TEST_CHECK(::chmod((files.folder / "plant.rs").c_str(), 0444) == 0);
    } else {
      fs::create_hard_link(files.folder / "plant.rs", files.home / "other");
    }
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("a");
    const auto start = std::chrono::steady_clock::now();
    rig.until([&] { return !rig.bar().notice.empty(); });
    const std::string says = std::string(locks ? "plant.rs is read-only." : "plant.rs has other hard links.")
        + " What was typed after it was dropped. You are still in bed.rs.";
    same(rig.bar().notice, says);
    while (std::chrono::steady_clock::now() - start < 5s) {
      rig.type("b");
      rig.frames(150ms);
      same(rig.bar().notice, says);
    }
    rig.frames(1200ms);
    rig.type("c");
    rig.until([&] { return rig.bar().notice.empty(); });
    TEST_CHECK(rig.saved("bed.rs").ends_with("bcwater();\n") && files.read("plant.rs") == kPlant);
  }

  // The user closes the editor, and goes back to the file before that they are asked about.
  void goesOnFromTheQuestion(const LateEngine& /*engine*/) {
    const Garden files;
    Rig rig(files);
    rig.edit("bed.rs");
    rig.key(XKB_KEY_F12);
    rig.type("x");
    rig.until([&] { return rig.edits("plant.rs") && rig.bar().unsaved; });
    rig.key(XKB_KEY_Escape);
    rig.back();
    rig.until([&] { return rig.asks(); });
    rig.frames(300ms);
    rig.answer("No");
    rig.until([&] { return rig.page().hasKeys() || rig.edits("bed.rs"); });
    TEST_CHECK(!rig.page().hasKeys());
    rig.key(XKB_KEY_Home, kCtrl);
    rig.type("y");
    same(rig.saved("bed.rs"), "ywater();\n");
    TEST_CHECK(files.untouched() && files.read("plant.rs") == kPlant);
  }

  // The user closes the editor while it is on its way to another file, which then does not come.
  // The bar says so when the command had still to wait for a key before it, as with all that was typed and not done.
  void stopsOnTheWay(const LateEngine& engine) {
    for (const auto& [changed, waits] : {std::pair(false, false), {true, false}, {true, true}}) {
      const Garden files;
      Rig rig(files);
      rig.edit("bed.rs");
      if (changed) {
        rig.key(XKB_KEY_End);
        rig.type(" ");
        rig.key(XKB_KEY_Home);
        rig.until([&] { return rig.edits("bed.rs") && rig.bar().unsaved; });
      }
      engine.delay(400, 400, 1);
      if (waits) {
        rig.key(XKB_KEY_Home);
      }
      rig.key(XKB_KEY_F12);
      rig.click(rig.slot()->stopEditingButton());
      if (changed) {
        rig.until([&] { return rig.asks(); });
        rig.frames(1200ms);
        rig.answer("No");
      }
      rig.until([&] { return rig.page().hasKeys() && !rig.bar().editing; });
      rig.until([&] { return !waits || rig.bar().notice == kGivenUp; });
      rig.frames(1200ms);
      engine.delay(0, 0, 1);
      TEST_CHECK(rig.page().hasKeys() && !rig.bar().editing && rig.shownName() == "bed.rs");
      same(rig.bar().notice, waits ? std::string_view(kGivenUp) : "");
      TEST_CHECK(files.untouched() && files.read("bed.rs") == kBed);
    }
  }

  // The same once it is known where to go, and only the other file is looked at first.
  void stopsBeforeItIsLeft(const LateEngine& /*engine*/) {
    for (const bool changed : {false, true}) {
      const Garden files;
      Rig rig(files);
      rig.jump();
      if (changed) {
        rig.type("x");
        rig.until([&] { return rig.edits("plant.rs") && rig.bar().unsaved; });
      }
      rig.back();
      rig.click(rig.slot()->stopEditingButton());
      if (changed) {
        rig.until([&] { return rig.asks(); });
        rig.frames(500ms);
        rig.answer("No");
      }
      rig.until([&] { return rig.page().hasKeys() && !rig.bar().editing; });
      rig.frames(500ms);
      TEST_CHECK(rig.page().hasKeys() && !rig.bar().editing && rig.shownName() == "plant.rs");
      TEST_CHECK(files.untouched() && files.read("plant.rs") == kPlant);
    }
  }
  // The way back leads to the text that was left, wherever edits since have moved it.
  void goesBackToTheSameText(const LateEngine& /*engine*/) {
    const Garden files;
    files.write("well.rs", "fn water() {}\n// note\nfn bed() { water(); }\n");
    Rig rig(files);
    rig.edit("well.rs");
    const auto use = [&] {
      rig.key(XKB_KEY_Home, kCtrl);
      rig.key(XKB_KEY_Down);
      rig.key(XKB_KEY_Down);
      rig.key(XKB_KEY_End);
      for (int i = 0; i < 8; ++i) {
        rig.key(XKB_KEY_Left);
      }
    };
    use(); // in the call, after `wa`
    rig.key(XKB_KEY_F12);
    rig.frames(300ms);
    rig.key(XKB_KEY_Down);
    rig.key(XKB_KEY_End);
    rig.type(" more");
    rig.back();
    rig.type("R");
    same(rig.saved("well.rs"), "fn water() {}\n// note more\nfn bed() { waRter(); }\n");
  }
} // namespace

int main(int argc, char** argv) {
  return runCases(
      argc, argv,
      {
          {"same-text", goesBackToTheSameText},
          {"filtered", goesToAFileThatIsFilteredOut},
          {"backup", goesToABackup},
          {"missing", saysThatAFileIsMissing},
          {"folder-of-file", waitsForTheFolderOfAFile},
          {"lost", saysWhatWasLost},
          {"still", saysWhereTheUserIs},
          {"question", goesOnFromTheQuestion},
          {"stops", stopsOnTheWay},
          {"stops-back", stopsBeforeItIsLeft},
      }
  );
}
