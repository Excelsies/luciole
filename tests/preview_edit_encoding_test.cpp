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

  // A Shift_JIS text with a single-byte backslash or tilde opens as CP932: the typed backslash is the byte 5C, and the
  // bytes that were not touched stay. One with 5C only inside a two-byte character stays Shift_JIS.
  void testBackslashFileOpensAsCp932(::test::SceneCapture& capture) {
    const Files files;
    struct Case {
      const char* name;
      const char* hex;
      const char* charset;
    };
    const Case cases[] = {
        {"path.txt", "433a5c6469725c82b182f10a", "CP932"},
        {"tilde.txt", "7e82b182f10a", "CP932"},
        {"ibm.txt", "433a5c2082b182f182c982bf82cdfbfc0a", "CP932"}, // a backslash and a code only CP932 has
        {"trail.txt", "955c82b182f10a", "SHIFT_JIS"},
    };
    for (const auto& item : cases) {
      files.write(item.name, fromHex(item.hex));
    }
    Rig rig(files, capture, files.folder);
    for (const auto& item : cases) {
      const auto original = fromHex(item.hex);
      editAs(rig, item.name, item.charset, false);
      const bool windows = std::string(item.charset) == "CP932";
      rig.type(windows ? "\\~" : "X");
      rig.saveKeys();
      TEST_CHECK(rig.bar().notice.empty());
      TEST_CHECK(files.read(item.name) == (windows ? "\\~" : "X") + original);
      stopEditing(rig);
    }
  }

  // A wave dash with no backslash is no reason to leave Shift_JIS: a typed U+301C saves as 81 60. With a backslash the
  // file opens as CP932, which reads 81 60 as the fullwidth tilde and cannot write U+301C: the save is refused.
  void testWaveDashStaysShiftJis(::test::SceneCapture& capture) {
    const Files files;
    const auto wave = fromHex("82b182f1816082c982bf82cd0a");
    const auto both = fromHex("433a5c82b182f1816082c982bf82cd0a");
    files.write("wave.txt", wave);
    files.write("both.txt", both);
    Rig rig(files, capture, files.folder);
    editAs(rig, "wave.txt", "SHIFT_JIS", false);
    typeCharacter(rig, 0x301C);
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.empty());
    TEST_CHECK(files.read("wave.txt") == "\x81\x60" + wave);
    stopEditing(rig);
    editAs(rig, "both.txt", "CP932", false);
    typeCharacter(rig, 0x301C);
    rig.saveKeys();
    std::println("both: {}", rig.bar().notice);
    TEST_CHECK(rig.bar().notice == "“〜” (U+301C) on line 1 is not in CP932.");
    TEST_CHECK(files.read("both.txt") == both);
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

  // The line count beside the file is the same after a save as after opening it. The bytes of č in UTF-16 hold 0x0D,
  // which ends no line.
  void testUtf16LinesAfterASave(::test::SceneCapture& capture) {
    const Files files;
    const auto wide = [](std::u16string_view text, bool bigEndian) {
      std::string bytes = bigEndian ? "\xFE\xFF" : "\xFF\xFE";
      for (const char16_t unit : text) {
        const auto high = static_cast<char>(unit >> 8);
        const auto low = static_cast<char>(unit & 0xFF);
        bytes += bigEndian ? std::string{high, low} : std::string{low, high};
      }
      return bytes;
    };
    struct Case {
      const char* name;
      bool bigEndian;
      std::u16string_view text;
      const char* charset;
    };
    const Case cases[] = {
        {"le-crlf.txt", false, u"\u010D\r\nb\r\n", "UTF-16LE"},
        {"be-crlf.txt", true, u"\u010D\r\nb\r\n", "UTF-16BE"},
        {"le-lf.txt", false, u"\u010D\nb\n", "UTF-16LE"},
        {"be-lf.txt", true, u"\u010D\nb\n", "UTF-16BE"},
    };
    for (const auto& item : cases) {
      files.write(item.name, wide(item.text, item.bigEndian));
    }
    Rig rig(files, capture, files.folder);
    for (const auto& item : cases) {
      const auto facts = [&] { return std::string(rig.slot().factsLabel().text()); };
      editAs(rig, item.name, item.charset, false);
      const auto opened = facts();
      std::println("{}: opened: {}", item.name, opened);
      TEST_CHECK(opened.contains("2 lines"));
      typeCharacter(rig, 0x10D);
      rig.saveKeys();
      rig.idle();
      std::println("{}: saved: {}", item.name, facts());
      TEST_CHECK(files.read(item.name) == wide(u"\u010D" + std::u16string(item.text), item.bigEndian));
      TEST_CHECK(facts().contains("2 lines"));
      const auto size = std::to_string(files.read(item.name).size());
      rig.frames([&] { return facts().starts_with(size + " bytes"); });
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
    rig.chooseNo();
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
      TEST_CHECK(rig.slot().factsLabel().text().contains(luciole::charsetLabel(charset)));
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

  // UTF-32 with a byte order mark, saved as UTF-32 with the same mark and order.
  void testUtf32(::test::SceneCapture& capture) {
    const Files files;
    files.write("w32.txt", "\xFF\xFE\0\0h\0\0\0i\0\0\0"s);
    Rig rig(files, capture, files.folder);
    editAs(rig, "w32.txt", "UTF-32LE", false);
    typeCharacter(rig, 0x1F600);
    rig.saveKeys();
    TEST_CHECK(files.read("w32.txt") == "\xFF\xFE\0\0\x00\xF6\x01\0h\0\0\0i\0\0\0"s);
    TEST_CHECK(rig.bar().notice.empty());
  }

  // ISO-2022 text keeps its escapes: the file ends back in ASCII (JP) or shifted in again (KR), where it did.
  void testIso2022(::test::SceneCapture& capture) {
    const Files files;
    files.write("jp.txt", "\x1B$B$\"\x1B(B\n");
    files.write(
        "kr.txt",
        "\x1B$)C\x0E"
        "0!\x0F\n"
    );
    Rig rig(files, capture, files.folder);
    editAs(rig, "jp.txt", "ISO-2022-JP");
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("jp.txt") == "X\x1B$B$\"\x1B(B\n");
    stopEditing(rig);
    editAs(rig, "kr.txt", "ISO-2022-KR");
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(
        files.read("kr.txt")
        == "\x1B$)CX\x0E"
           "0!\x0F\n"
    );
  }

  // Mixed endings are written as the most common one, as for UTF-8, with the notice that says so.
  void testMixedEndingsThroughAnEncoding(::test::SceneCapture& capture) {
    const Files files;
    files.write("mixed.txt", "a\xE9\r\nb\nc\r\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "mixed.txt", "WINDOWS-1252");
    TEST_CHECK(rig.bar().notice.contains("CRLF"));
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("mixed.txt") == "Xa\xE9\r\nb\r\nc\r\n");
  }

  // Vietnamese in Windows-1258: a precomposed letter is written as the base letter and the mark that the file has; a
  // text that has the base letter and the mark apart reads as one letter, so it would be written differently.
  void testWindows1258(::test::SceneCapture& capture) {
    const Files files;
    files.write("vi.txt", "\xE2\xEC\n");
    files.write("apart.txt", "a\xEC\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "vi.txt", "WINDOWS-1258");
    typeCharacter(rig, 0x1EA5);
    rig.saveKeys();
    TEST_CHECK(files.read("vi.txt") == "\xE2\xEC\xE2\xEC\n");
    stopEditing(rig);
    showsAs(rig, "apart.txt", "WINDOWS-1258", true);
    TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason == "Saving would change parts you did not edit.");
  }

  // A letter typed as a base and a combining mark is saved as the letter the code page has, so the saved file is
  // offered for editing again and reads as the same text.
  void testDecomposedLetterSavesAsOneLetter(::test::SceneCapture& capture) {
    const Files files;
    files.write("viet.txt", "\xE2\xEC\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "viet.txt", "WINDOWS-1258");
    typeCharacter(rig, 'e');
    typeCharacter(rig, 0x301);
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice.empty());
    TEST_CHECK(files.read("viet.txt") == "\xE9\xE2\xEC\n");
    stopEditing(rig);
    editAs(rig, "viet.txt", "WINDOWS-1258");
    TEST_CHECK(rig.bar().enableAvailable || rig.bar().editing);
  }

  // A character that shows as nothing is named by its code point alone.
  void testInvisibleCharacterIsNamedByItsCodePoint(::test::SceneCapture& capture) {
    const Files files;
    files.write("plain.txt", "one\n");
    Rig rig(files, capture, files.folder);
    editAs(rig, "plain.txt", "WINDOWS-1252");
    typeCharacter(rig, 0x200B);
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == "U+200B on line 1 is not in Windows-1252.");
    TEST_CHECK(files.read("plain.txt") == "one\n");
  }

  // A table in a legacy encoding is not edited: the table editor works on UTF-8 bytes.
  void testLegacyTableIsNotEdited(::test::SceneCapture& capture) {
    const Files files;
    files.write("wide.csv", "\xFF\xFEn\0,\0m\0\n\0"s);
    files.write("data.csv", "name,city\ncaf\xE9,Z\xFCrich\n");
    Rig rig(files, capture, files.folder);
    rig.select("data.csv");
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.bar().shown && !rig.bar().reason.empty(); });
    TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason == "This file is not UTF-8 text.");
    // UTF-16 is refused as it is for any table: the table editor works on UTF-8 bytes.
    rig.select("wide.csv");
    rig.frame();
    rig.skew += luciole::WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.bar().shown && rig.bar().reason.contains("UTF-16"); });
    TEST_CHECK(
        !rig.bar().enableAvailable && rig.bar().reason == "This file is UTF-16 LE text, which cannot be edited."
    );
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
  testBackslashFileOpensAsCp932(*capture);
  testWaveDashStaysShiftJis(*capture);
  testUtf16(*capture);
  testUtf16LinesAfterASave(*capture);
  testCharacterThatIsNotInTheEncoding(*capture);
  testRefusalInTheQuestion(*capture);
  testChangedOnDisk(*capture);
  testHandChosenEncodings(*capture);
  testEncodingStaysAfterTheSave(*capture);
  testFileThatWouldChange(*capture);
  testUtf32(*capture);
  testIso2022(*capture);
  testMixedEndingsThroughAnEncoding(*capture);
  testWindows1258(*capture);
  testDecomposedLetterSavesAsOneLetter(*capture);
  testInvisibleCharacterIsNamedByItsCodePoint(*capture);
  testLegacyTableIsNotEdited(*capture);
  std::println("preview-edit-encoding: all checks passed");
  return 0;
}
