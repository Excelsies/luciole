#include "imaging/text_charset.h"
#include "preview_edit_rig.h"
#include "text_charset_samples.h"

#include <string>
#include <tuple>
#include <unistd.h>

// Editing a file shown through another encoding: it is saved back in that encoding, a character the encoding lacks
// refuses the save and is named, and a file that would change on a save is not offered.
namespace {
  using namespace luciole::test::edit;
  using namespace std::string_literals;
  using luciole::test::charsetSample;
  using luciole::test::fromHex;

  void showsAs(Rig& rig, std::string_view name, std::string_view charset, bool byHand) {
    rig.visit(name);
    if (byHand) {
      rig.slot().encodingRow().onChosen(std::string(charset));
    }
    rig.frames([&] { return rig.slot().encodingRow().encoding().chosen == charset && rig.offered(); });
  }

  // Selects `name`, has it shown as `charset` (chosen by hand, or as the preview detects it) and presses Enable
  // Editing.
  void editAs(Rig& rig, std::string_view name, std::string_view charset, bool byHand = true) {
    showsAs(rig, name, charset, byHand);
    TEST_CHECK(rig.bar().enableAvailable && rig.bar().reason.empty());
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.codeEditor() != nullptr && rig.editor->textFocused() && rig.codeEditor()->settled(); });
    TEST_CHECK(rig.bar().editing && !rig.bar().unsaved);
  }

  void stopEditing(Rig& rig) {
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(!rig.editor->gate().editing());
  }

  void typeCharacter(Rig& rig, std::uint32_t codePoint) { TEST_CHECK(rig.key(codePoint, 0, codePoint)); }

  // The bytes on disk are in the encoding, the parts that were not touched are the bytes they were, and the line
  // endings stay.
  void testWindows1252(::test::SceneCapture& capture) {
    const Files files;
    const std::string original = "na\xEFve \x80\r\nbeta\r\nwei\xDF\r\n";
    files.write("latin.txt", original);
    Rig rig(files, capture, files.folder);
    editAs(rig, "latin.txt", "WINDOWS-1252");
    rig.type("X");
    TEST_CHECK(files.read("latin.txt") == original); // only Save writes
    rig.saveKeys();
    TEST_CHECK(files.read("latin.txt") == "X" + original);
    TEST_CHECK(rig.bar().notice.empty() && !rig.editor->unsaved());
    typeCharacter(rig, 0xE9); // a character the encoding has
    rig.saveKeys();
    TEST_CHECK(files.read("latin.txt") == "X\xE9" + original);
    TEST_CHECK(rig.bar().notice.empty() && rig.codeEditor() != nullptr);
  }

  // The encodings of the preview's own detection: the file is edited as it is shown, without a choice.
  void testDetectedEncodings(::test::SceneCapture& capture) {
    const Files files;
    struct Case {
      const char* label;
      const char* name;
      std::uint32_t typed;
      std::string character; // the bytes of the typed character in the encoding
    };
    const Case cases[] = {
        {"Windows-1252", "a.txt", 0xE9, "\xE9"},
        {"KOI8-R", "b.txt", 0x44F, "\xD1"},
        {"Shift_JIS", "c.txt", 0x3042, "\x82\xA0"},
    };
    for (const auto& item : cases) {
      files.write(item.name, fromHex(charsetSample(item.label).hex));
    }
    Rig rig(files, capture, files.folder);
    for (const auto& item : cases) {
      const auto& sample = charsetSample(item.label);
      const auto bytes = fromHex(sample.hex);
      editAs(rig, item.name, sample.charset, false);
      typeCharacter(rig, item.typed);
      rig.saveKeys();
      TEST_CHECK(files.read(item.name) == item.character + bytes);
      TEST_CHECK(rig.bar().notice.empty());
      stopEditing(rig);
    }
  }

  // UTF-16 with a byte order mark: the mark, the byte order and the line endings stay.
  void testUtf16(::test::SceneCapture& capture) {
    const Files files;
    const auto wide = [](std::string_view ascii, bool bigEndian, bool mark) {
      std::string bytes = mark ? (bigEndian ? "\xFE\xFF" : "\xFF\xFE") : "";
      for (const char c : ascii) {
        bytes += bigEndian ? std::string{'\0', c} : std::string{c, '\0'};
      }
      return bytes;
    };
    const std::string text = "hi\r\nyo\r\n";
    files.write("le.txt", wide(text, false, true));
    files.write("be.txt", wide(text, true, true));
    files.write("bare.txt", wide(text, false, false));
    Rig rig(files, capture, files.folder);
    struct Case {
      const char* name;
      bool bigEndian;
      bool mark;
      const char* charset;
    };
    for (const auto& item :
         {Case{"le.txt", false, true, "UTF-16LE"}, Case{"be.txt", true, true, "UTF-16BE"},
          Case{"bare.txt", false, false, "UTF-16LE"}}) {
      editAs(rig, item.name, item.charset, false);
      typeCharacter(rig, 0x151); // ő is in every form of Unicode
      rig.saveKeys();
      const std::string typed = item.bigEndian ? "\x01\x51"s : "\x51\x01"s;
      const std::string mark = item.mark ? (item.bigEndian ? "\xFE\xFF"s : "\xFF\xFE"s) : ""s;
      TEST_CHECK(files.read(item.name) == mark + typed + wide(text, item.bigEndian, false));
      stopEditing(rig);
    }
  }

  // A character the encoding lacks refuses the save with a sentence naming it: nothing is written, the editor and
  // its text stay, and the save works once the character is gone.
  void testCharacterThatIsNotInTheEncoding(::test::SceneCapture& capture) {
    const Files files;
    const std::string original = "na\xEFve\r\nbeta\r\nwei\xDF";
    const auto path = files.write("latin.txt", original);
    const auto before = revisionOf(path);
    Rig rig(files, capture, files.folder);
    editAs(rig, "latin.txt", "WINDOWS-1252");
    (void)rig.key(XKB_KEY_End, KeyMod::Ctrl);
    typeCharacter(rig, 0x151);
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == "“ő” (U+0151) on line 3 is not in Windows-1252.");
    TEST_CHECK(files.read("latin.txt") == original && revisionOf(path) == before);
    TEST_CHECK(rig.editor->unsaved() && rig.bar().unsaved && rig.codeEditor() != nullptr && rig.bar().editing);
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-encoding-refused.png");
    TEST_CHECK(rig.key(XKB_KEY_BackSpace));
    typeCharacter(rig, 'e');
    rig.saveKeys();
    TEST_CHECK(files.read("latin.txt") == original + "e");
    TEST_CHECK(rig.bar().notice.empty() && !rig.editor->unsaved());
  }

  // The first missing character is named, wherever it is; a question left open by leaving shows the sentence too.
  void testRefusalInTheQuestion(::test::SceneCapture& capture) {
    const Files files;
    files.write("jis.txt", "\x82\xB1\x82\xF1\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "jis.txt", "SHIFT_JIS");
    typeCharacter(rig, 0x1F600);
    rig.key(XKB_KEY_Escape);
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    TEST_CHECK(rig.question && rig.question->sentence == "“\U0001F600” (U+1F600) on line 1 is not in Shift_JIS.");
    TEST_CHECK(files.read("jis.txt") == "\x82\xB1\x82\xF1\n");
    rig.answerNo();
    rig.frames([&] { return rig.offered(); });
  }

  // A file that changed on disk is refused as for UTF-8 files, and the file written elsewhere stays.
  void testChangedOnDisk(::test::SceneCapture& capture) {
    const Files files;
    files.write("latin.txt", "caf\xE9\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "latin.txt", "WINDOWS-1252");
    rig.type("1");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    files.write("latin.txt", "written elsewhere\n");
    rig.frames([&] { return rig.bar().notice.contains("changed on disk"); });
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.contains("changed on disk") && rig.editor->unsaved());
    TEST_CHECK(files.read("latin.txt") == "written elsewhere\n");
  }

  // An empty file shown as a legacy encoding by hand; and a UTF-8 file shown as one: its bytes come back as they
  // were with the edit in them.
  void testHandChosenEncodings(::test::SceneCapture& capture) {
    const Files files;
    files.write("empty.txt", "");
    files.write("utf8.txt", "caf\xC3\xA9\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "empty.txt", "WINDOWS-1252");
    typeCharacter(rig, 0xE9);
    rig.saveKeys();
    TEST_CHECK(files.read("empty.txt") == "\xE9");
    stopEditing(rig);
    editAs(rig, "utf8.txt", "WINDOWS-1252");
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("utf8.txt") == "Xcaf\xC3\xA9\n");
  }

  // The encoding row is out of the way while editing, and the file is shown in the encoding it was saved in once
  // editing stops, however it came to be shown that way.
  void testEncodingStaysAfterTheSave(::test::SceneCapture& capture) {
    const Files files;
    files.write("hand.txt", "caf\xC3\xA9\n");
    files.write("found.txt", fromHex(charsetSample("KOI8-R").hex));
    Rig rig(files, capture, files.folder);
    for (const auto& [name, charset, byHand] :
         {std::tuple{"hand.txt", "WINDOWS-1252", true}, std::tuple{"found.txt", "KOI8-R", false}}) {
      editAs(rig, name, charset, byHand);
      TEST_CHECK(rig.slot().encodingRow().encoding().chosen.empty());
      rig.type("X");
      rig.saveKeys();
      stopEditing(rig);
      TEST_CHECK(rig.slot().encodingRow().encoding().chosen == charset);
      TEST_CHECK(rig.slot().factsLabel().text().contains(std::string(luciole::charsetLabel(charset))));
      rig.visit("hand.txt" == std::string_view(name) ? "found.txt" : "hand.txt"); // away and back
      rig.visit(name);
      rig.frames([&] { return rig.slot().encodingRow().encoding().chosen == charset; });
    }
  }

  // Bytes that a save would change are not offered; the sentence says so, and the button does nothing.
  void testFileThatWouldChange(::test::SceneCapture& capture) {
    const Files files;
    files.write("dup.txt", "a\x87\x90\n");
    Rig rig(files, capture, files.folder);
    showsAs(rig, "dup.txt", "CP932", true);
    TEST_CHECK(!rig.bar().enableAvailable && !rig.slot().enableEditingButton().enabled());
    TEST_CHECK(rig.bar().reason == "Saving would change parts you did not edit.");
    TEST_CHECK(rig.bar().notice == rig.bar().reason);
    rig.click(rig.slot().enableEditingButton());
    TEST_CHECK(!rig.editor->gate().editing() && rig.codeEditor() == nullptr);
  }

  // A table in a legacy encoding is not edited: the table editor works on UTF-8 bytes.
  void testLegacyTableIsNotEdited(::test::SceneCapture& capture) {
    const Files files;
    files.write("data.csv", "name,city\ncaf\xE9,Z\xFCrich\n");
    Rig rig(files, capture, files.folder);
    rig.select("data.csv");
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.bar().shown && !rig.bar().reason.empty(); });
    TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason == "This file is not UTF-8 text.");
  }
} // namespace

int main() {
  if (::geteuid() == 0) {
    return 77; // root writes read-only files, so those refusals cannot be shown
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return ::test::kSkipExitCode;
  }
  setPalette(luciole::test::tiles::testPalette());
  testWindows1252(*capture);
  testDetectedEncodings(*capture);
  testUtf16(*capture);
  testCharacterThatIsNotInTheEncoding(*capture);
  testRefusalInTheQuestion(*capture);
  testChangedOnDisk(*capture);
  testHandChosenEncodings(*capture);
  testEncodingStaysAfterTheSave(*capture);
  testFileThatWouldChange(*capture);
  testLegacyTableIsNotEdited(*capture);
  std::println("preview-edit-encoding: all checks passed");
  return 0;
}
