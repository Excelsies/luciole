#include "app/page/edit_recovery.h"
#include "app/page/preview_edit_engine.h"
#include "app/page/preview_edit_text.h"
#include "app/page/project_files.h"
#include "config/text_places.h"
#include "editing/text_buffer.h"
#include "fs/background_job.h"
#include "fs/xdg_dirs.h"
#include "incant/engine_path.h"
#include "preview_edit_rig.h"
#include "ui/controls/engine_editor_view.h"
#include "ui/controls/find_bar.h"
#include "ui/controls/name_list.h"
#include "ui/controls/place_list.h"

#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <iostream>

// A look at a.txt that waits, on its worker, until it is let go. Each read, save and look at a file asks for its place
// once.
namespace {
  struct Held {
    std::atomic<int> in = 0; // the look this many from now on
    std::atomic<bool> waits = false;
    std::atomic<bool> goes = false;

    void hold(int which) {
      waits = false;
      goes = false;
      in = which;
    }
  };
  std::array<Held, 2> heldLooks;
  Held heldCopy; // the write of a recovery copy
} // namespace

extern "C" int mkostemp(char* _template, int flags) {
  static const auto real = std::bit_cast<int (*)(char*, int)>(::dlsym(RTLD_NEXT, "mkostemp64"));
  if (std::string_view(_template).contains("/recovery-") && heldCopy.in > 0 && --heldCopy.in == 0) {
    heldCopy.waits = true;
    while (!heldCopy.goes) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  return real(_template, flags);
}

extern "C" char* realpath(const char* name, char* resolved) noexcept {
  static const auto real = std::bit_cast<char* (*)(const char*, char*)>(::dlsym(RTLD_NEXT, "realpath"));
  if (std::string_view(name).ends_with("/files/a.txt")) {
    for (auto& held : heldLooks) {
      if (held.in > 0 && --held.in == 0) {
        held.waits = true;
        while (!held.goes) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }
    }
  }
  return real(name, resolved);
}

// Editing a text file in the column preview through the text engine: saving, a file that changed on disk, files it does
// not take, an engine that is missing or ends, and the built-in editor in its place.
namespace {
  using namespace luciole;
  using namespace luciole::test::edit;

  EngineEditorView* view(const Rig& rig) { return viewIn<EngineEditorView>(rig.slot().content()); }

  std::filesystem::path program() { return incant::findEngine(incant::EnginePlaces::fromProcess()).value(); }

  struct EngineRig : Rig {
    EngineRig(const Files& files, ::test::SceneCapture& capture) : Rig(files, capture, files.folder) {
      editor->setUsesEngine(true);
      if (std::getenv("LUCIOLE_TEST_WRAPPED") != nullptr) {
        editor->setWraps(true, true);
      }
    }

    void edit(std::string_view name) {
      visit(name);
      TEST_CHECK(bar().enableAvailable);
      click(slot().enableEditingButton());
      settle();
      TEST_CHECK(bar().editing && !bar().unsaved && editor->textFocused());
    }
    void settle() {
      frames([this] { return settled(); });
    }
    // The list shows a file that then opens by itself.
    void arrive(std::string_view name) {
      select(name);
      frame();
      skew += WorkbenchPreview::kDwell;
      settle();
    }
    bool settled() const { return view(*this) != nullptr && view(*this)->settled(); }
  };

  void savesExactBytes(::test::SceneCapture& capture) {
    const Files files;
    files.write("mixed.rs", "\xEF\xBB\xBFone\r\ntwo\nthree");
    EngineRig rig(files, capture);
    rig.edit("mixed.rs");
    rig.type("X");
    rig.settle();
    TEST_CHECK(
        rig.bar().unsaved && rig.bar().saveAvailable && files.read("mixed.rs") == "\xEF\xBB\xBFone\r\ntwo\nthree"
    );
    rig.saveKeys();
    TEST_CHECK(files.read("mixed.rs") == "\xEF\xBB\xBFXone\r\ntwo\nthree");
    rig.settle();
    TEST_CHECK(!rig.bar().unsaved && !rig.editor->unsaved());
    rig.type("Y");
    rig.saveKeys(); // the identity of our own save was kept
    TEST_CHECK(files.read("mixed.rs") == "\xEF\xBB\xBFXYone\r\ntwo\nthree" && rig.asks == 0);
    // Undone to what is saved, the text is not modified.
    rig.type("Z");
    TEST_CHECK(rig.editor->unsaved());
    (void)rig.key('z', KeyMod::Ctrl);
    rig.settle();
    TEST_CHECK(!rig.editor->unsaved() && !rig.bar().unsaved);
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(view(rig) == nullptr);
  }

  // The pane as a whole, with the editor drawn in it.
  void drawsInThePane(::test::SceneCapture& capture) {
    const Files files;
    files.write(
        "tally.rs",
        "use std::collections::HashMap;\n\n/// How often each word occurs.\npub struct Tally {\n    words: "
        "HashMap<String, "
        "usize>,\n    total: usize,\n}\n\nimpl Tally {\n    pub fn add(&mut self, text: &str) {\n        for word in "
        "text.split_whitespace() {\n            // Upper case and lower case count as one word.\n            "
        "*self.words.entry(word.to_lowercase()).or_insert(0) += 1;\n            self.total += 1;\n        }\n    }\n\n"
        "    pub fn share(&self, word: &str) -> f64 {\n        let count = "
        "self.words.get(word).copied().unwrap_or(0);\n"
        "        count as f64 / self.total.max(1) as f64\n    }\n}\n\nfn main() {\n    let mut tally = Tally { words: "
        "HashMap::new(), total: 0 };\n    tally.add(\"the cat and the \\\"hat\\\"\");\n    println!(\"{:.2}\", "
        "tally.share(\"the\"));\n}\n"
    );
    EngineRig rig(files, capture);
    rig.edit("tally.rs");
    rig.type("// ");
    rig.settle();
    rig.idle();
    keepForViewing(rig.pixels, "preview-edit-engine.png");
    float x = 0;
    float y = 0;
    Node::absolutePosition(view(rig), x, y);
    const auto at = view(rig)->cellRect(1, 0);
    TEST_CHECK(at.has_value());
    const auto background = luciole::test::tiles::bytesOf(palette.surfaceContainerLow);
    TEST_CHECK(rig.pixels.at(static_cast<int>(x + at->x) + 2, static_cast<int>(y + at->y) + 2) == background);
  }

  // The signs of the parts that fold come with the pointer, by a frame that asks for no layout.
  void redrawsForThePointer(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "fn a() {\n    a();\n}\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    float x = 0;
    float y = 0;
    Node::absolutePosition(view(rig), x, y);
    const auto move = [&](float beside) { rig.dispatcher.pointerMotion(x + beside, y + 20, ++rig.serial); };
    // Inside the gutter, past the edge that resizes the preview.
    constexpr float kGutter = 10;
    rig.dispatcher.pointerEnter(x + kGutter, y + 20, ++rig.serial);
    rig.settle();
    move(150);
    rig.settle();
    const auto asked = rig.frameRequests;
    const auto redraws = rig.redraws;
    move(kGutter);
    TEST_CHECK(rig.redraws == redraws + 1 && rig.frameRequests == asked);
  }

  void asksBeforeReplacing(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    files.write("a.txt", "theirs, longer\n");
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(files.read("a.txt") == "theirs, longer\n" && rig.question->replaces && !rig.question->sentence.empty());
    // Keep Editing writes nothing and loses nothing.
    rig.chooseNo();
    TEST_CHECK(files.read("a.txt") == "theirs, longer\n" && rig.editor->unsaved() && view(rig) != nullptr);
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    TEST_CHECK(files.read("a.txt") == "1mine\n" && !rig.editor->unsaved() && !rig.question);
    // The answer was for that one save.
    files.write("a.txt", "theirs again\n");
    rig.type("2");
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "theirs again\n" && rig.editor->unsaved());
    // A question that ended says nothing of the next one: the file changed, and not once more.
    const auto changed = i18n::tr("editing.engine.replace-sentence");
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.question->sentence == changed);
    rig.chooseNo();
    files.write("a.txt", "theirs a third time\n");
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.question->sentence == changed);
  }

  // Only the version that the question was about is replaced: one that becomes another, goes or comes back before the
  // answer or while the text is made ready is asked about again, with what is true then.
  void asksAgainAboutAThirdVersion(::test::SceneCapture& capture) {
    const std::string none; // no such file
    for (const auto& [leaves, asked] : {std::pair{false, false}, {false, true}, {true, false}, {true, true}}) {
      for (const auto& [second, third] :
           {std::pair{std::string("theirs, version two\n"), std::string("version three\n")},
            std::pair{std::string("theirs, version two\n"), none}, std::pair{none, std::string("version three\n")}}) {
        const Files files;
        const auto put = [&](const std::string& bytes) {
          if (bytes.empty()) {
            std::filesystem::remove(files.folder / "a.txt");
          } else {
            files.write("a.txt", bytes);
          }
        };
        const auto started = files.temp.path() / "started";
        const auto goOn = files.temp.path() / "go-on";
        files.write("a.txt", "mine\n");
        EngineRig rig(files, capture);
        rig.edit("a.txt");
        rig.editor->setFormatters(
            {{.files = {"*.txt"},
              .command =
                  {"sh", "-c",
                   std::format(
                       "echo > '{}'; while [ ! -e '{}' ]; do sleep 0.01; done; cat", started.native(), goOn.native()
                   )},
              .onSave = true}}
        );
        rig.type("1");
        put(second);
        std::ofstream{goOn};
        if (leaves) {
          rig.click(rig.slot().stopEditingButton());
          rig.frames([&] { return rig.question.has_value(); });
          rig.answerSave(); // which says that the file changed
          rig.frames([&] { return rig.question.has_value() && !rig.question->sentence.empty(); });
        } else {
          rig.saveKeys();
          rig.frames([&] { return rig.question.has_value(); });
          TEST_CHECK(rig.question->missing == second.empty());
        }
        std::filesystem::remove(goOn);
        std::filesystem::remove(started);
        const auto asks = rig.asks;
        const auto told = rig.told.size();
        if (asked) {
          put(third); // which nobody hears of in time
          rig.question->save();
        } else {
          rig.question->save();
          rig.frames([&] { return std::filesystem::exists(started); });
          put(third);
        }
        std::ofstream{goOn};
        rig.frames([&] { return !rig.editor->saving(); });
        rig.frames([&] { return leaves ? rig.told.size() > told : rig.asks > asks; });
        TEST_CHECK(files.read("a.txt") == third && std::filesystem::exists(files.folder / "a.txt") == !third.empty());
        TEST_CHECK(rig.editor->unsaved() && rig.question->replaces == !leaves);
        TEST_CHECK(leaves || rig.question->missing == third.empty());
        const auto* const says = third.empty()
            ? (leaves ? "editing.engine.save-again-to-write" : "editing.engine.missing-sentence")
            : second.empty()
            ? (leaves ? "editing.engine.save-again-to-replace-returned" : "editing.engine.replace-returned-sentence")
            : (leaves ? "editing.engine.save-again-to-replace-newer" : "editing.engine.replace-newer-sentence");
        TEST_CHECK(rig.question->sentence == i18n::tr(says));
        // Answered once more, it is replaced.
        rig.answerSave();
        TEST_CHECK(files.read("a.txt") == "1mine\n");
      }
    }
  }

  // What is heard of while the question is open changes the question, and its answer is for what it says then. The
  // version it was asked about already does not.
  void replacesTheQuestion(::test::SceneCapture& capture) {
    for (const bool leaves : {false, true}) {
      for (const bool returns : {false, true}) {
        const Files files;
        files.write("a.txt", "mine\n");
        EngineRig rig(files, capture);
        rig.edit("a.txt");
        rig.type("1");
        if (returns) {
          std::filesystem::remove(files.folder / "a.txt");
        } else {
          files.write("a.txt", "theirs, version two\n");
        }
        if (leaves) {
          TEST_CHECK(!rig.editor->leave([] {}));
          rig.frames([&] { return rig.question.has_value(); });
          rig.answerSave();
        } else {
          rig.saveKeys();
          rig.frames([&] { return rig.question.has_value(); });
        }
        const auto first = rig.question->sentence;
        rig.idle();
        rig.idle(); // long enough for the listing to list that version
        TEST_CHECK(rig.question->sentence == first && rig.asks == 1);
        files.write("a.txt", "theirs, and another version\n");
        rig.frames([&] { return rig.question && rig.question->sentence != first; });
        const auto* const says = returns
            ? (leaves ? "editing.engine.save-again-to-replace-returned" : "editing.engine.replace-returned-sentence")
            : (leaves ? "editing.engine.save-again-to-replace-newer" : "editing.engine.replace-newer-sentence");
        TEST_CHECK(rig.question->sentence == i18n::tr(says) && !rig.question->missing);
        TEST_CHECK(rig.dismissals == (leaves ? 0 : 1)); // the one that was shown is closed
        TEST_CHECK(rig.asks == (leaves ? 1 : 2) && files.read("a.txt") == "theirs, and another version\n");
        rig.answerSave();
        TEST_CHECK(files.read("a.txt") == "1mine\n" && !rig.question);
      }
    }
  }

  // The question about leaving says that the file changed, and its Save then replaces it. Closed instead, it allows
  // nothing: the next save asks.
  // A file that changes on disk is taken over when nothing would be lost, line breaks and byte order mark with it.
  void takesWhatTheFileHolds(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\ntwo\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.key(XKB_KEY_Down);
    rig.settle();
    const std::string theirs = "\xEF\xBB\xBFzero\r\none\ntwo\n";
    files.write("a.txt", theirs);
    const auto lines = [&] { return view(rig)->lineCount(); };
    rig.frames([&] { return rig.settled() && lines() == 4; });
    TEST_CHECK(!rig.editor->unsaved() && rig.bar().notice.empty() && files.read("a.txt") == theirs);
    // Our next save is of that file, so nothing is asked. The caret stayed on its text.
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(rig.asks == 0 && files.read("a.txt") == "\xEF\xBB\xBFzero\r\none\nXtwo\n");
    // With changes of its own, the text stays.
    rig.type("Y");
    files.write("a.txt", "theirs once more, and longer\n");
    rig.frames([&] { return !rig.bar().notice.empty(); });
    TEST_CHECK(rig.editor->unsaved() && lines() == 4);
    // And it stays when the file is none the editor takes.
    files.write("b.txt", "fine\n");
    rig.key('z', KeyMod::Ctrl);
    rig.key(XKB_KEY_Escape);
    if (rig.question) {
      rig.chooseNo();
    }
    rig.idle();
    rig.edit("b.txt");
    files.write("b.txt", std::string("nul\0byte\n", 9));
    rig.frames([&] { return !rig.bar().notice.empty(); });
    TEST_CHECK(!rig.editor->unsaved() && lines() == 2);
  }

  // Typing, closing the editor or another change while a changed file is read: no save writes over what the editor has
  // not shown.
  void losesNoneWhileReading(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    const auto change = [&](std::string_view bytes) {
      files.write("a.txt", bytes);
      rig.frames([&] { return rig.editor->reloading(); }); // the answer comes with the next frame at the earliest
    };
    change("theirs, longer\n");
    TEST_CHECK(rig.editor->key({.sym = 'X', .utf32 = 'X', .modifiers = 0, .pressed = true}));
    rig.frames([&] { return !rig.editor->reloading() && !rig.bar().notice.empty(); });
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(files.read("a.txt") == "theirs, longer\n");
    rig.answerSave();
    TEST_CHECK(files.read("a.txt") == "Xmine\n");
    rig.idle();

    change("theirs, and longer than that\n");
    TEST_CHECK(rig.editor->key({.sym = XKB_KEY_Escape, .utf32 = 0, .modifiers = 0, .pressed = true}));
    TEST_CHECK(!rig.editor->file() && !rig.editor->reloading());
    rig.idle();
    TEST_CHECK(files.read("a.txt") == "theirs, and longer than that\n");
  }

  void until(const std::function<bool()>& done) {
    for (int round = 0; round < 10'000 && !done(); ++round) {
      Rig::pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(done());
  }

  // The text itself refuses it too when an edit is on its way.
  void keepsAnUnansweredEdit() {
    incant::EditedText text(incant::Engine::shared(program()).value());
    bool opened = false;
    text.open("a.txt", "one\n", [&](const auto& refusal) { opened = !refusal; });
    until([&] { return opened; });
    text.edit(incant::request::insert("X"));
    text.reload("theirs\n");
    std::optional<std::string> bytes;
    text.content([&](auto given) { bytes = given.value(); });
    until([&] { return bytes.has_value(); });
    TEST_CHECK(bytes == "Xone\n");
  }

  void asksWhileLeaving(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    files.write("a.txt", "theirs, longer\n");
    const auto leave = [&] {
      TEST_CHECK(!rig.editor->leave([] {}));
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(!rig.question->replaces);
      rig.answerSave();
      TEST_CHECK(files.read("a.txt") == "theirs, longer\n" && rig.question && !rig.question->sentence.empty());
    };
    leave();
    rig.dismiss();
    TEST_CHECK(rig.editor->unsaved() && !rig.question);
    // Nothing is asked by itself after that, also when the file changes once more.
    files.write("a.txt", "theirs, longer still\n");
    rig.idle();
    rig.idle();
    TEST_CHECK(!rig.question);
    files.write("a.txt", "theirs, longer\n");
    rig.idle();
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(files.read("a.txt") == "theirs, longer\n" && rig.question->replaces);
    TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.replace-sentence"));
    rig.chooseNo();
    leave();
    TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.save-again-to-replace"));
    rig.answerSave();
    TEST_CHECK(files.read("a.txt") == "1mine\n" && !rig.question);
  }

  // The question about the changed file waits while its tab is out of sight, and a leave asks meanwhile. Whatever comes
  // of the leave, nothing of the first question is lost, or it is gone altogether.
  void asksOnceTheLeaveIsOver(::test::SceneCapture& capture) {
    enum class Then : std::uint8_t { Closed, SavedAndClosed, RefusedAndClosed, ChangedAndClosed, No };
    for (const auto then :
         {Then::Closed, Then::SavedAndClosed, Then::RefusedAndClosed, Then::ChangedAndClosed, Then::No}) {
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      files.write("a.txt", "theirs, version two\n");
      rig.saveKeys();
      rig.frames([&] { return rig.question.has_value(); });
      const auto first = rig.question->sentence;
      rig.editor->keepQuestion();
      rig.mayAsk = false;
      rig.dismiss();
      bool resumed = false;
      TEST_CHECK(!rig.editor->leave([&] { resumed = true; }));
      rig.mayAsk = true;
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(!rig.question->replaces);
      auto expected = first;
      if (then == Then::SavedAndClosed) {
        rig.answerSave(); // which finds what the first question was about
      } else if (then == Then::RefusedAndClosed) {
        const auto other = files.temp.path() / "other-name";
        std::filesystem::create_hard_link(files.folder / "a.txt", other);
        rig.answerSave();
        std::filesystem::remove(other);
        TEST_CHECK(rig.question->sentence == i18n::tr("editing.save.hard-links"));
      } else if (then == Then::ChangedAndClosed) {
        files.write("a.txt", "theirs, and version three\n");
        rig.answerSave();
        expected = i18n::tr("editing.engine.replace-newer-sentence");
        TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.save-again-to-replace-newer"));
      }
      const auto theirs = files.read("a.txt");
      if (then == Then::No) {
        rig.chooseNo();
        rig.idle();
        TEST_CHECK(resumed && !rig.question && !rig.editor->gate().editing() && files.read("a.txt") == theirs);
        continue;
      }
      rig.dismiss();
      rig.frames([&] { return resumed; });
      rig.idle();
      TEST_CHECK(rig.editor->unsaved() && files.read("a.txt") == theirs);
      if (then == Then::RefusedAndClosed) {
        TEST_CHECK(!rig.question); // the refusal was the answer to that save, and the next one asks
        rig.saveKeys();
      }
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.question->replaces && rig.question->sentence == expected);
      rig.answerSave();
      TEST_CHECK(files.read("a.txt") == "1mine\n" && !rig.question);
    }
  }

  // A look at the changed file that is answered late says nothing: when the question is answered meanwhile, when it is
  // about a later version by then, while a save finds out for itself, and when it cannot tell what is there.
  void ignoresALateLook(::test::SceneCapture& capture) {
    enum class Then : std::uint8_t { Closed, Newer, Saving, Unknown };
    for (const auto then : {Then::Closed, Then::Newer, Then::Saving, Then::Unknown}) {
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      files.write("a.txt", "theirs, longer\n");
      rig.saveKeys();
      rig.frames([&] { return rig.question.has_value(); });
      rig.frames([&] { return rig.row("a.txt", files.read("a.txt").size()).has_value(); });
      rig.idle();
      auto& look = heldLooks[0];
      look.hold(2); // the listing reads the file first
      files.write("a.txt", "theirs, longer still\n");
      rig.frames([&] { return look.waits.load(); });
      const auto asks = rig.asks;
      if (then == Then::Closed) {
        rig.dismiss();
      } else if (then == Then::Newer) {
        files.write("a.txt", "theirs, the longest of them\n");
        rig.frames([&] { return rig.asks == asks + 1 && rig.question; });
      } else if (then == Then::Unknown) {
        TEST_CHECK(::chmod(files.folder.c_str(), 0300) == 0);
      } else {
        auto& save = heldLooks[1];
        save.hold(1);
        rig.question->save();
        rig.frames([&] { return save.waits.load(); });
        TEST_CHECK(rig.editor->saving() && !rig.question);
      }
      look.goes = true;
      rig.idle();
      rig.idle();
      if (then == Then::Closed) {
        TEST_CHECK(rig.asks == asks && !rig.question);
      } else if (then == Then::Newer) {
        TEST_CHECK(rig.asks == asks + 1 && rig.question);
      } else if (then == Then::Unknown) {
        TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
        TEST_CHECK(rig.asks == asks && rig.question);
      } else {
        TEST_CHECK(rig.editor->saving() && rig.asks == asks && !rig.question);
        heldLooks[1].goes = true;
        rig.frames([&] { return rig.asks == asks + 1 && rig.question; });
        TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.replace-newer-sentence"));
      }
      if (rig.question) {
        const auto there = files.read("a.txt");
        rig.dismiss();
        TEST_CHECK(files.read("a.txt") == there);
      }
      TEST_CHECK(rig.editor->unsaved());
    }
  }

  // Why a save was refused stays in the bar when the change of the file is heard of after it, until the next edit or
  // save.
  void saysWhyItWasRefused(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    files.write("a.txt", "theirs, longer\n");
    const auto other = files.temp.path() / "other-name";
    std::filesystem::create_hard_link(files.folder / "a.txt", other);
    rig.saveKeys();
    const auto why = i18n::tr("editing.save.hard-links");
    TEST_CHECK(rig.bar().notice == why);
    for (int i = 0; i < 4; ++i) {
      rig.idle(); // long enough for the listing to list the change
      TEST_CHECK(rig.bar().notice == why);
    }
    rig.type("2");
    rig.settle();
    TEST_CHECK(rig.bar().notice == i18n::tr("editing.engine.changed-while-edited")); // which was heard of meanwhile
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == why);
    std::filesystem::remove(other);
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice != why && files.read("a.txt") == "theirs, longer\n");
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    TEST_CHECK(rig.bar().notice.empty() && files.read("a.txt") == "12mine\n");
    // Nor does it outlive a save that is done, or the news that the file changed.
    TEST_CHECK(::chmod(files.folder.c_str(), 0500) == 0);
    rig.type("0");
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == i18n::tr("editing.save.folder-read-only"));
    TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
    heldLooks[0].hold(1);
    TEST_CHECK(rig.key('s', KeyMod::Ctrl));
    rig.frames([&] { return heldLooks[0].waits.load(); });
    TEST_CHECK(rig.editor->saving() && rig.bar().notice.empty()); // nor the start of one
    heldLooks[0].goes = true;
    rig.frames([&] { return !rig.editor->saving(); });
    TEST_CHECK(rig.bar().notice.empty() && files.read("a.txt") == "120mine\n");
    files.write("a.txt", "theirs once\n");
    rig.type("9");
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    rig.dismiss();
    files.write("a.txt", "theirs, and twice\n");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.changed-while-edited"); });
    // The same after the question about the change was answered.
    files.write("a.txt", "theirs again\n");
    rig.type("3");
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    files.write("a.txt", "theirs, and read only\n", 0444);
    std::filesystem::permissions(files.folder, std::filesystem::perms(0555));
    rig.frames([&] { return rig.question && rig.question->sentence.contains("once more"); });
    rig.answerSave();
    const auto readOnly = rig.bar().notice;
    rig.idle();
    rig.idle();
    TEST_CHECK(rig.bar().notice == readOnly);
    TEST_CHECK(::geteuid() == 0 || readOnly == i18n::tr("editing.save.folder-read-only"));
    std::filesystem::permissions(files.folder, std::filesystem::perms(0755));
  }

  // A link comes in the place of the file, or a link leads on: neither is followed by a save, asked for or not, and the
  // bar says where the name leads. The question about a changed file goes, as there is none to replace.
  void savesWhatWasOpened(::test::SceneCapture& capture) {
    enum class When : std::uint8_t { BeforeTyping, BeforeSaving, WhileAsked, WhileLeaving };
    for (const auto when : {When::BeforeTyping, When::BeforeSaving, When::WhileAsked, When::WhileLeaving}) {
      for (const bool dangling : {false, true}) {
        const Files files;
        files.write("a.txt", "mine\n");
        const auto outside = files.temp.path() / "outside.txt";
        if (!dangling) {
          std::ofstream(outside) << "outside\n";
        }
        EngineRig rig(files, capture);
        rig.edit("a.txt");
        const auto sentence = leadsElsewhere(std::filesystem::canonical(files.temp.path()) / "outside.txt");
        const auto swap = [&] {
          std::filesystem::remove(files.folder / "a.txt");
          std::filesystem::create_symlink(outside, files.folder / "a.txt");
        };
        if (when == When::BeforeTyping) {
          swap();
          rig.frames([&] { return !rig.bar().notice.empty(); });
          TEST_CHECK(rig.bar().notice == sentence || dangling);
          TEST_CHECK(view(rig)->lineCount() == 2 && !rig.editor->unsaved()); // the text is that of the file
          rig.type("1");
          rig.saveKeys();
        } else if (when == When::BeforeSaving) {
          rig.type("1");
          swap();
          rig.saveKeys();
        } else {
          rig.type("1");
          files.write("a.txt", "theirs, longer\n");
          if (when == When::WhileLeaving) {
            TEST_CHECK(!rig.editor->leave([] {}));
            rig.frames([&] { return rig.question.has_value(); });
            rig.answerSave();
          } else {
            rig.saveKeys();
          }
          rig.frames([&] { return rig.question.has_value(); });
          swap();
          if (when == When::WhileLeaving) {
            rig.frames([&] { return rig.question->sentence == sentence; });
            rig.answerSave();
            TEST_CHECK(rig.question->sentence == sentence);
            rig.dismiss();
            rig.saveKeys();
          } else {
            rig.frames([&] { return !rig.question; });
          }
        }
        TEST_CHECK(rig.bar().notice == sentence && !rig.question && rig.editor->unsaved());
        rig.saveKeys();
        rig.idle();
        TEST_CHECK(rig.bar().notice == sentence && !rig.question && rig.editor->unsaved());
        TEST_CHECK(std::filesystem::is_symlink(files.folder / "a.txt"));
        TEST_CHECK(dangling ? !std::filesystem::exists(outside) : files.read("../outside.txt") == "outside\n");
        // Once the name leads to the file again, that is saved, after the question as it is another revision.
        std::filesystem::remove(files.folder / "a.txt");
        files.write("a.txt", "back\n");
        rig.saveKeys();
        rig.frames([&] { return rig.question.has_value(); });
        rig.answerSave();
        TEST_CHECK(files.read("a.txt") == "1mine\n" && rig.bar().notice.empty());
      }
    }
    // A file that is opened through a link, of its folder, is saved through it and stays there, until that leads on.
    const Files files;
    files.write("a.txt", "mine\n");
    const auto real = files.temp.path() / "real";
    std::filesystem::rename(files.folder, real);
    std::filesystem::create_symlink("real", files.folder);
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.saveKeys();
    TEST_CHECK(files.read("../real/a.txt") == "1mine\n" && !rig.editor->unsaved() && rig.bar().notice.empty());
    std::filesystem::remove(real / "a.txt");
    rig.type("2");
    rig.saveKeys();
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    TEST_CHECK(files.read("../real/a.txt") == "12mine\n" && !rig.editor->unsaved()); // written anew
    const auto far = files.temp.path() / "far";
    std::filesystem::create_directory(far);
    std::filesystem::copy(real / "a.txt", far / "a.txt");
    std::filesystem::remove(files.folder);
    std::filesystem::create_symlink("far", files.folder);
    rig.type("3");
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == leadsElsewhere(std::filesystem::canonical(far / "a.txt")) && rig.editor->unsaved());
    TEST_CHECK(files.read("../far/a.txt") == "12mine\n");
  }

  void keepsTheTextWhenAWriteFails(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "text\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    TEST_CHECK(::chmod(files.folder.c_str(), 0500) == 0);
    rig.saveKeys();
    TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
    TEST_CHECK(files.read("a.txt") == "text\n" && rig.editor->unsaved() && !rig.bar().notice.empty());
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "1text\n" && !rig.editor->unsaved());
  }

  // The find bar's fields take the keys as the text does: the page's shortcuts stand down, and Ctrl+S still saves.
  void findsInThePane(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one two\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    TEST_CHECK(rig.key('f', KeyMod::Ctrl));
    rig.type("two");
    rig.frames([&] { return rig.settled() && view(rig)->findBar()->outcome() == "1 of 1"; });
    TEST_CHECK(rig.editor->textFocused() && !rig.editor->unsaved() && view(rig)->findBar()->focused() != nullptr);
    keepForViewing(rig.pixels, "engine-find-in-pane.png");
    TEST_CHECK(rig.key('h', KeyMod::Ctrl) && rig.key(XKB_KEY_Tab));
    rig.type("2");
    TEST_CHECK(rig.key(XKB_KEY_Return));
    rig.frames([&] { return rig.settled() && rig.editor->unsaved(); });
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "one 2\n");
    TEST_CHECK(rig.key(XKB_KEY_Escape));
    TEST_CHECK(view(rig)->findBar() == nullptr && rig.editor->textFocused() && rig.editor->file());
  }

  // A file over the built-in editor's limit is offered and edited.
  void editsLargerFiles(::test::SceneCapture& capture) {
    const Files files;
    std::string text;
    while (text.size() < std::size_t{3} << 20U) {
      text += "a line of plain text\n";
    }
    files.write("large.txt", text);
    EngineRig rig(files, capture);
    rig.edit("large.txt");
    (void)rig.key(XKB_KEY_End, KeyMod::Ctrl);
    rig.type("end");
    rig.saveKeys();
    TEST_CHECK(files.read("large.txt") == text + "end" && !rig.editor->unsaved());
  }

  // Text in another encoding is edited in the built-in editor, in the encoding shown, and saved back in it.
  void editsOtherEncodings(::test::SceneCapture& capture) {
    const Files files;
    const std::string latin = "na\xEFve \x80\r\nwei\xDF\r\n";
    files.write("latin.txt", latin);
    std::string lines;
    while (lines.size() <= kEngineProbeBytes) {
      lines += "a line of plain text\n";
    }
    files.write("late.txt", lines + "\xE9\n"); // which the start of the file does not show
    while (lines.size() <= editing::kEditByteLimit) {
      lines += "a line of plain text\n";
    }
    files.write("large.txt", latin + lines);
    EngineRig rig(files, capture);
    const auto show = [&](std::string_view name) {
      rig.visit(name);
      rig.slot().encodingRow().onChosen("WINDOWS-1252");
      rig.frames([&] {
        return rig.slot().encodingRow().encoding().chosen == "WINDOWS-1252"
            && (rig.offered() || !rig.bar().reason.empty());
      });
    };
    for (const std::string name : {"latin.txt", "late.txt"}) {
      const auto original = files.read(name);
      show(name);
      TEST_CHECK(rig.bar().enableAvailable);
      rig.click(rig.slot().enableEditingButton());
      rig.frames([&] { return rig.codeEditor() != nullptr && rig.editor->textFocused(); });
      TEST_CHECK(view(rig) == nullptr);
      rig.type("X");
      rig.saveKeys();
      TEST_CHECK(files.read(name) == "X" + original && !rig.editor->unsaved());
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
    }
    show("large.txt");
    TEST_CHECK(!rig.bar().enableAvailable && rig.bar().reason == i18n::tr(kTooLargeToEditKey));
  }

  std::uint32_t caretOf(const Rig& rig) { return view(rig)->caretPosition().value(); }

  void openMenu(EngineRig& rig, float x, float y) {
    rig.menu.clear();
    float left = 0;
    float top = 0;
    Node::absolutePosition(view(rig), left, top);
    rig.dispatcher.pointerEnter(left + x, top + y, ++rig.serial);
    (void)rig.dispatcher.pointerButton(left + x, top + y, BTN_RIGHT, true, ++rig.serial, 0, false);
    (void)rig.dispatcher.pointerButton(left + x, top + y, BTN_RIGHT, false, ++rig.serial, 0, false);
    rig.frames([&] { return !rig.menu.empty(); });
  }

  const EditorCommand* command(const EngineRig& rig, std::string_view label) {
    for (const auto& group : rig.menu) {
      const auto found = std::ranges::find(group, label, &EditorCommand::label);
      if (found != group.end()) {
        return &*found;
      }
    }
    return nullptr;
  }

  // Prose and code each have a setting of their own, which the menu changes for every file of that kind.
  void wrapsByTheKindOfText(::test::SceneCapture& capture) {
    const Files files;
    const std::string line = std::string(400, 'x') + " " + std::string(400, 'y') + "\n";
    for (const auto* const name : {"a.txt", "b.md", "c.rs", "d.unknown"}) {
      files.write(name, line);
    }
    const auto offered = [&](EngineRig& rig) {
      openMenu(rig, 100, 5);
      return command(rig, "Wrap Long Lines");
    };
    EngineRig rig(files, capture);
    rig.editor->setWraps(false, false);
    rig.edit("a.txt");
    if (!view(rig)->mayWrap()) {
      rig.editor->setWraps(true, true);
      rig.settle();
      TEST_CHECK(offered(rig) == nullptr && view(rig)->maxScrollX() > 0);
      return;
    }
    const auto next = [&](std::string_view name) {
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
      rig.edit(name);
      rig.settle();
    };
    TEST_CHECK(!view(rig)->wrapped()); // not before the settings say so
    rig.editor->setWraps(true, false);
    rig.settle();
    TEST_CHECK(view(rig)->wrapped() && view(rig)->maxScrollX() == 0);
    TEST_CHECK(offered(rig)->on == true && offered(rig)->enabled && !offered(rig)->shortcut);
    next("c.rs");
    TEST_CHECK(!view(rig)->wrapped() && view(rig)->maxScrollX() > 0);
    offered(rig)->run();
    rig.settle();
    TEST_CHECK(view(rig)->wrapped() && rig.wraps == std::vector{std::pair(false, true)});
    TEST_CHECK(!rig.editor->unsaved());
    next("b.md");
    TEST_CHECK(view(rig)->wrapped());
    offered(rig)->run();
    rig.settle();
    TEST_CHECK(!view(rig)->wrapped() && view(rig)->maxScrollX() > 0 && offered(rig)->on == false);
    TEST_CHECK(rig.wraps.size() == 2 && rig.wraps.back() == std::pair(true, false));
    const auto stale = offered(rig)->run;
    next("d.unknown");
    TEST_CHECK(!view(rig)->wrapped()); // plain text as well
    next("c.rs");
    TEST_CHECK(view(rig)->wrapped());
    stale();
    rig.settle();
    TEST_CHECK(rig.wraps.back() == std::pair(true, true) && view(rig)->wrapped());
  }

  // The field of the outline counts as the text for the page, and going to a declaration can be undone like a jump.
  void listsWhatTheFileDeclares(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "fn first() {}\nfn second() {}\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.settle();
    TEST_CHECK(rig.key('O', KeyMod::Ctrl | KeyMod::Shift));
    rig.type("sec");
    rig.frames([&] { return rig.settled() && view(rig)->places() != nullptr && view(rig)->places()->count() == 2; });
    TEST_CHECK(rig.editor->textFocused() && !rig.editor->unsaved() && view(rig)->places()->shownCount() == 1);
    TEST_CHECK(rig.key(XKB_KEY_Return));
    rig.frames([&] { return rig.settled() && caretOf(rig) == 17; });
    TEST_CHECK(view(rig)->places() == nullptr && rig.editor->textFocused() && rig.editor->file());
    TEST_CHECK(rig.key(XKB_KEY_minus, KeyMod::Ctrl | KeyMod::Alt));
    rig.frames([&] { return rig.settled() && caretOf(rig) == 0; });
    // It goes with the file that is edited.
    TEST_CHECK(rig.key('O', KeyMod::Ctrl | KeyMod::Shift));
    rig.click(rig.slot().stopEditingButton());
    rig.idle();
    TEST_CHECK(!rig.editor->file());
  }

  // From one place in the texts to another and back, over the question when there are unsaved changes.
  void goesToPlaces(::test::SceneCapture& capture) {
    constexpr auto kBack = KeyMod::Ctrl | KeyMod::Alt;
    const Files files;
    const std::string first = "fn alone() {}\n" + std::string(200, '\n') + "fn main() { alone(); }\n";
    const auto call = static_cast<std::uint32_t>(first.find("alone();"));
    files.write("a.rs", first);
    files.write("b.rs", "\n\nfn b() { alone(); }\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    openMenu(rig, 100, 5);
    TEST_CHECK(rig.menu.size() == (view(rig)->mayWrap() ? 6 : 5) && rig.menu[0].size() >= 4);
    TEST_CHECK(!rig.menu[0][0].enabled && !rig.menu[0][1].enabled); // nothing is selected
    TEST_CHECK(!command(rig, "Go Back")->enabled);                  // and nothing is behind
    const auto stale = rig.menu[0][3].run;                          // runs after its view is gone, below

    // Within the file: to the declaration and back.
    const auto file = *rig.editor->file();
    rig.editor->goTo(file, call);
    rig.settle();
    TEST_CHECK(caretOf(rig) == call && view(rig)->scrollY() > 0);
    TEST_CHECK(rig.key(XKB_KEY_F12));
    rig.frames([&] { return rig.settled() && caretOf(rig) == 3; });
    openMenu(rig, 100, 5);
    TEST_CHECK(command(rig, "Go Back")->enabled);
    command(rig, "Go Back")->run();
    rig.frames([&] { return rig.settled() && caretOf(rig) == call; });
    TEST_CHECK(rig.key(XKB_KEY_minus, kBack));
    rig.settle();
    const auto start = caretOf(rig);
    TEST_CHECK(start < 14);                    // where goTo() was called from
    TEST_CHECK(rig.key(XKB_KEY_minus, kBack)); // nowhere left to go
    rig.settle();
    TEST_CHECK(caretOf(rig) == start && rig.opens.empty());

    // The uses of the name at the caret, here from its declaration.
    rig.editor->goTo(file, 4);
    rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_F12, KeyMod::Shift));
    rig.frames([&] { return rig.uses.has_value(); });
    TEST_CHECK(rig.uses->file == file && rig.uses->places.name == "alone");
    TEST_CHECK(rig.uses->places.places.size() == 2 && rig.uses->places.places[1].start == call);

    // The declaration of a name this file does not declare is looked for in the others.
    rig.uses.reset();
    rig.editor->goTo(file, call);
    rig.settle();
    rig.type("not_");
    rig.settle();
    TEST_CHECK(rig.key(XKB_KEY_F12));
    rig.frames([&] { return rig.uses.has_value(); });
    TEST_CHECK(rig.uses->file == file && rig.uses->places.of == incant::PlacesOf::Declarations);
    TEST_CHECK(rig.uses->places.places.empty() && rig.uses->places.name == "not_alone");
    rig.uses->turn.reset(); // the search has ended
    while (rig.editor->unsaved()) {
      TEST_CHECK(rig.key('z', KeyMod::Ctrl));
      rig.settle();
    }
    rig.editor->goTo(file, 4);
    rig.settle();

    // To another file with unsaved changes: closing the question keeps everything, No goes there.
    const auto other = Location::fromPath((files.folder / "b.rs").native());
    rig.type("X");
    rig.uses->choose({.file = other, .position = 11, .name = {}});
    rig.frames([&] { return rig.question.has_value(); });
    std::exchange(rig.question, std::nullopt)->closed();
    rig.settle();
    TEST_CHECK(rig.opens.empty() && rig.editor->unsaved());
    rig.uses->choose({.file = other, .position = 11, .name = {}});
    rig.frames([&] { return rig.question.has_value(); });
    const auto question = *std::exchange(rig.question, std::nullopt);
    question.no();
    question.closed();
    rig.frames([&] { return !rig.opens.empty(); });
    TEST_CHECK(rig.opens == std::vector{other} && !rig.editor->file());
    rig.frames([&] { return rig.bar().enableAvailable; });
    rig.idle();
    TEST_CHECK(!rig.editor->file()); // the first file is only shown again
    rig.arrive("b.rs");
    TEST_CHECK(rig.editor->file() == other && rig.editor->textFocused() && caretOf(rig) == 11);
    stale();

    // Back to the first file, at the place it was left from.
    TEST_CHECK(rig.key(XKB_KEY_minus, kBack));
    rig.frames([&] { return rig.opens.size() == 2; });
    rig.arrive("a.rs");
    TEST_CHECK(caretOf(rig) == 5 && files.read("a.rs") == first);
    // A file nothing leads to is offered, and not opened.
    rig.key(XKB_KEY_Escape);
    rig.idle();
    TEST_CHECK(!rig.editor->file());
    rig.visit("b.rs");
    rig.idle();
    TEST_CHECK(!rig.editor->file() && rig.bar().enableAvailable);
  }

  void refusesOtherFiles() {
    const Files files;
    const auto read = [&](const char* name, std::string_view bytes) {
      return readEngineFile(Location::fromPath(files.write(name, bytes).native()), CancelToken{});
    };
    TEST_CHECK(read("ok.txt", "caf\xC3\xA9\n")->bytes == "caf\xC3\xA9\n" && read("empty.txt", "").has_value());
    const auto refused = i18n::tr("editing.unavailable.not-utf8");
    TEST_CHECK(read("latin.txt", "caf\xE9\n").error() == refused);
    TEST_CHECK(read("zero.txt", std::string_view("a\0b", 3)).error() == refused);
    const auto key =
        read("key.txt", "-----BEGIN OPENSSH PRIVATE KEY-----\nabc\n-----END OPENSSH PRIVATE KEY-----\n").error();
    TEST_CHECK(key == i18n::tr("editing.unavailable.private-key"));
    const auto large = read("large.txt", std::string(kEngineByteLimit + 1, 'a')).error();
    TEST_CHECK(large == i18n::tr(kTooLargeForEngineKey));
    TEST_CHECK(read("fits.txt", std::string(kEngineByteLimit, 'a')).has_value());
    // The probe reads the start only, which may end inside a character.
    const auto probe = [&](std::string_view bytes) {
      return probeEngineFile(Location::fromPath(files.write("probe.txt", bytes).native()), CancelToken{});
    };
    const std::string start(kEngineProbeBytes - 1, 'a');
    TEST_CHECK(probe(start + "\xC3\xA9 and more")->bytes.size() == kEngineProbeBytes);
    TEST_CHECK(!probe("\xE9" + start + "more") && !probe(std::string("\0", 1) + start + "more") && !probe("caf\xC3"));
    TEST_CHECK(!probe(start.substr(1) + std::string("\0", 1) + "a and more")); // a NUL just before the cut
  }

  void keepsRecoveryCopies() {
    const Files files;
    const auto directory = files.home / "luciole";
    auto copy = RecoveryCopy::write(directory, "some text");
    TEST_CHECK(copy.has_value() && (*copy)->read() == "some text");
    TEST_CHECK(std::filesystem::is_empty(directory)); // it has no name
    TEST_CHECK(!RecoveryCopy::write(files.write("file", ""), "x").has_value());
  }

  // Runs the main loop until `done`.
  // One copy for each interval with changes in it and none without; a dead engine's copy is what a save writes.
  void savesTheCopyOfADeadEngine() {
    const Files files;
    luciole::test::editor::MemoryClipboard clipboard;
    auto engine = incant::Engine::shared(program()).value();
    EngineEditSession session(engine, std::chrono::milliseconds(150));
    bool opened = false;
    session.open("a.txt", "text\n", [&](auto result) { opened = result.has_value(); });
    until([&] { return opened; });
    std::vector<std::string> said;
    PreviewEditEvents events;
    events.refused = [&](std::string sentence) { said.push_back(std::move(sentence)); };
    auto shown = session.makeView(clipboard, std::move(events));
    auto* const editor = static_cast<EngineEditorView*>(shown.get());
    const auto type = [&](char c) {
      const auto code = static_cast<std::uint32_t>(c);
      TEST_CHECK(editor->key({.sym = code, .utf32 = code, .modifiers = 0, .pressed = true}));
    };
    const auto wait = [&](int time) {
      const auto end = Clock::now() + std::chrono::milliseconds(time);
      until([&] { return Clock::now() >= end; });
    };
    wait(200);
    TEST_CHECK(session.copiedBytes() == 0);
    type('a');
    type('b');
    until([&] { return session.copiedBytes() > 0; });
    TEST_CHECK(session.copiedBytes() == 7);
    wait(400);
    TEST_CHECK(session.copiedBytes() == 7); // nothing changed since
    type('c');
    until([&] { return session.text().settled(); });
    TEST_CHECK(::kill(engine->pid(), SIGKILL) == 0);
    until([&] { return session.text().closed(); });
    TEST_CHECK(said.size() == 1 && session.modified());
    std::expected<std::string, std::string> bytes = std::unexpected("none");
    session.requestFileBytes([&](auto given) { bytes = std::move(given); });
    until([&] { return bytes.has_value(); });
    TEST_CHECK(*bytes == (session.copiedBytes() > 7 ? "abctext\n" : "abtext\n") && session.savesCopy());
    session.saved(session.revision());
    TEST_CHECK(!session.modified());
    session.dropView();
  }

  // The one rule of how often, by the size of the text.
  void timesCopiesByTheSize() {
    constexpr std::size_t kMiB = std::size_t{1024} * 1024;
    const auto is = [](std::size_t size, int first, int apart) {
      const auto timing = EngineEditSession::copyTiming(size);
      return timing.first == std::chrono::seconds(first) && timing.apart == std::chrono::milliseconds(apart);
    };
    TEST_CHECK(is(0, 2, 5000) && is(kMiB, 2, 5000));
    TEST_CHECK(is(kMiB + 1, 5, 5000));
    TEST_CHECK(is(kMiB * 33 / 2, 5, 32'500)); // half way from 1 MiB to 32 MiB
    TEST_CHECK(is(32 * kMiB, 5, 60'000) && is(64 * kMiB, 5, 60'000));
  }

  // Up to 1 MiB a copy comes 2 seconds after a change and then at most every 5 seconds; a larger text waits 5 seconds
  // for its first one. After a save the next change is copied as the first one was.
  void copiesAsOftenAsTheSizeAllows(std::size_t size) {
    const Files files;
    luciole::test::editor::MemoryClipboard clipboard;
    auto engine = incant::Engine::shared(program()).value();
    EngineEditSession session(engine);
    bool opened = false;
    session.open("a.txt", std::string(size, 'x') + '\n', [&](auto result) { opened = result.has_value(); });
    until([&] { return opened; });
    auto shown = session.makeView(clipboard, {});
    auto* const editor = static_cast<EngineEditorView*>(shown.get());
    const auto type = [&](char c) {
      const auto code = static_cast<std::uint32_t>(c);
      TEST_CHECK(editor->key({.sym = code, .utf32 = code, .modifiers = 0, .pressed = true}));
      until([&] { return session.text().settled(); });
    };
    // Whether a copy is written within so long.
    const auto copies = [&](std::chrono::milliseconds within) {
      const auto before = session.copiedBytes();
      const auto end = Clock::now() + within;
      while (session.copiedBytes() == before && Clock::now() < end) {
        Rig::pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return session.copiedBytes() > before;
    };
    using std::chrono::seconds;
    type('a');
    if (size > 1024 * 1024) {
      TEST_CHECK(!copies(seconds(4)) && copies(seconds(3)));
    } else {
      TEST_CHECK(!copies(seconds(1)) && copies(seconds(2)));
      type('b');
      TEST_CHECK(!copies(seconds(3)) && copies(seconds(4)));
      TEST_CHECK(!copies(seconds(6))); // nothing changed
      type('c');
      TEST_CHECK(copies(seconds(3)));
      session.saved(session.revision());
      type('d');
      TEST_CHECK(!copies(seconds(1)) && copies(seconds(2)));
    }
    session.dropView();
  }

  // A text that is unchanged again has no copy, and the next change is copied as the first one was: also when the
  // save that made it so came while a copy was being written.
  void copiesSoonAfterUnchangedAgain(bool saveDuringACopy) {
    const Files files;
    luciole::test::editor::MemoryClipboard clipboard;
    auto engine = incant::Engine::shared(program()).value();
    EngineEditSession session(engine);
    bool opened = false;
    session.open("a.txt", "text\n", [&](auto result) { opened = result.has_value(); });
    until([&] { return opened; });
    auto shown = session.makeView(clipboard, {});
    auto* const editor = static_cast<EngineEditorView*>(shown.get());
    const auto key = [&](std::uint32_t sym, std::uint32_t modifiers, std::uint32_t utf32) {
      TEST_CHECK(editor->key({.sym = sym, .utf32 = utf32, .modifiers = modifiers, .pressed = true}));
    };
    const auto copies = [&](std::chrono::seconds within) {
      const auto before = session.copiedBytes();
      const auto end = Clock::now() + within;
      until([&] { return session.copiedBytes() > before || Clock::now() >= end; });
      return session.copiedBytes() > before;
    };
    key('a', 0, 'a');
    until([&] { return session.text().settled(); });
    if (saveDuringACopy) {
      // Only the timer runs, so the copy starts and its answer is not heard yet.
      std::this_thread::sleep_for(std::chrono::milliseconds(2100));
      TimerManager::instance().tick();
      TEST_CHECK(session.copiedBytes() == 0);
      session.saved(session.revision());
      key('b', 0, 'b');
      TEST_CHECK(copies(std::chrono::seconds(3))); // the copy that was on its way
    } else {
      TEST_CHECK(copies(std::chrono::seconds(9)));
      key('z', KeyMod::Ctrl, 0);
      until([&] { return session.text().settled() && !session.modified(); });
      key('b', 0, 'b');
    }
    TEST_CHECK(copies(std::chrono::seconds(9)));
    session.dropView();
  }

  void putNumber(std::string& out, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      out += static_cast<char>((value >> shift) & 0xFFU);
    }
  }

  // Requests by their number in the protocol.
  constexpr int kOpen = 1;
  constexpr int kLook = 3;
  constexpr int kSave = 13;
  constexpr int kCopy = 17;
  constexpr int kFind = 18;
  constexpr int kType = 27;
  constexpr int kGo = incant::request::kGo;

  // In place of a reason: the engine ends there.
  constexpr auto kEnds = static_cast<incant::FailureReason>(255);

  // This program as an engine that answers with a failure for `reason` from the `count`th request of `from` on, and
  // then only gives the text for a copy.
  int failingEngine(int from, int count, incant::FailureReason reason) {
    int edits = 0;
    int asked = 0;
    for (std::string head(4, '\0'); std::cin.read(head.data(), 4);) {
      const auto number = [](const std::string& bytes, std::size_t at) {
        std::uint32_t value = 0;
        std::memcpy(&value, bytes.data() + at, 4);
        return value;
      };
      std::string frame(number(head, 0), '\0');
      std::cin.read(frame.data(), std::ssize(frame));
      const auto operation = static_cast<int>(frame[4]);
      if (operation == kOpen && frame.contains("ends")) {
        return 1; // on this file
      }
      edits += operation == kType ? 1 : 0;
      asked += operation == from ? 1 : 0;
      if (reason == kEnds && asked >= count) {
        return 1;
      }
      std::string reply = frame.substr(0, 4);
      if (operation == 21) {
        reply += '\4';
        putNumber(reply, 0);
        putNumber(reply, 5);
        reply += "kept\n";
      } else if (asked >= count || (operation == kOpen && frame.contains("refused"))) {
        reply += '\0';
        putNumber(reply, 6);
        reply += "failed";
        reply += static_cast<char>(reason);
      } else if (operation == 1) {
        reply += '\1';
        putNumber(reply, 0);
        reply += '\0';
      } else {
        reply += '\2';
        putNumber(reply, number(frame, 5));
        putNumber(reply, 1); // lines
        reply += static_cast<char>(edits);
        for (const std::uint32_t value : {1U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 4U}) { // a caret, its place, one row
          putNumber(reply, value);
        }
        reply += "text\1";
        putNumber(reply, 0);
      }
      std::string size;
      putNumber(size, static_cast<std::uint32_t>(reply.size()));
      std::cout << size << reply << std::flush;
    }
    return 0;
  }

  // Leaves the test's own engine in place again.
  struct EngineChoice {
    std::string real = program();
    EngineChoice() = default;
    ~EngineChoice() { g_setenv("INCANT_ENGINE", real.c_str(), TRUE); }
    EngineChoice(const EngineChoice&) = delete;
    EngineChoice& operator=(const EngineChoice&) = delete;
  };

  // Starts this program as that engine from now on.
  void useFailingEngine(const Files& files, int from, int count, incant::FailureReason reason) {
    const auto script = files.temp.path() / "engine";
    std::ofstream(script)
        << "#!/bin/sh\nexec '"
        << std::filesystem::read_symlink("/proc/self/exe").native()
        << std::format("' --failing-engine {} {} {}\n", from, count, static_cast<int>(reason));
    TEST_CHECK(::chmod(script.c_str(), 0700) == 0);
    g_setenv("INCANT_ENGINE", script.c_str(), TRUE);
  }

  // Whatever request hears of it first, the text is closed at once and still gives a copy. Any other reason leaves it
  // open, and only a refusal is told.
  void heedsReasons() {
    using enum incant::FailureReason;
    namespace request = incant::request;
    const std::string real = program();
    const Files files;
    struct Heard {
      bool closed = false;
      bool modified = false;
      std::string told;
      std::string answered;
      bool operator==(const Heard&) const = default;
    };
    const auto hear = [&](int from, incant::FailureReason reason, const std::function<void(incant::EditedText&)>& act) {
      useFailingEngine(files, from, 1, reason);
      Heard heard;
      auto text = std::make_unique<incant::EditedText>(incant::Engine::shared(program()).value());
      bool opened = false;
      text->open("a.txt", "text", [&](const auto& refusal) { opened = !refusal; });
      until([&] { return opened; });
      int closings = 0;
      text->onClosed = [&] { ++closings; };
      text->onRefused = [&](const std::string& why) { heard.told += why; };
      act(*text);
      if (reason == Document && from != kCopy) {
        until([&] { return closings > 0; }); // before anything else is asked
      }
      text->ask(request::copy(), [&](const incant::Reply& reply) {
        heard.answered = std::get<incant::Failure>(reply).message;
      });
      until([&] { return !heard.answered.empty(); });
      heard.closed = text->closed();
      heard.modified = text->modified();
      TEST_CHECK(closings == (heard.closed ? 1 : 0));
      std::string copy;
      text->copy([&](auto bytes) { copy = bytes.value(); });
      until([&] { return !copy.empty(); });
      TEST_CHECK(copy == "kept\n");
      return heard;
    };
    const auto edits = [](auto& text) { text.edit(request::type("x")); };
    TEST_CHECK(
        (hear(kType, Document, edits) == Heard{.closed = true, .modified = true, .told = {}, .answered = "failed"})
    );
    TEST_CHECK((
        hear(kType, Refused, edits) == Heard{.closed = false, .modified = false, .told = "failed", .answered = "failed"}
    ));
    TEST_CHECK(
        (hear(kType, TextChanged, edits) == Heard{.closed = false, .modified = false, .told = {}, .answered = "failed"})
    );
    const Heard closed{.closed = true, .modified = false, .told = {}, .answered = "failed"};
    TEST_CHECK(hear(kLook, Document, [](auto& text) { text.look(0, 5); }) == closed);
    TEST_CHECK(hear(kCopy, Document, [](auto&) {}) == closed);
    std::optional<incant::EditedText::ContentError> error;
    const auto saves = [&](auto& text) { text.content([&](auto bytes) { error = bytes.error(); }); };
    TEST_CHECK(hear(kSave, Document, saves) == closed && error == incant::EditedText::ContentError::Refused);
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
  }

  // What an engine does not say it can do is not asked of it, and the command is not there.
  void offersWhatTheEngineCan(::test::SceneCapture& capture) {
    const EngineChoice choice;
    const Files files;
    files.write("a.txt", "text");
    useFailingEngine(files, kGo, 1, incant::FailureReason::Document);
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    openMenu(rig, 100, 5);
    TEST_CHECK(command(rig, "Outline") != nullptr && command(rig, "Go to Line") == nullptr);
    TEST_CHECK(command(rig, "Select Next Occurrence") == nullptr && !rig.key('d', KeyMod::Ctrl));
    TEST_CHECK(!rig.key('g', KeyMod::Ctrl) && view(rig)->places() == nullptr && rig.bar().notice.empty());
  }

  // On its way to where the file was left, a text says that place, not its start.
  void keepsThePlaceMeanwhile() {
    EngineEditSession session(incant::Engine::shared(program()).value());
    bool opened = false;
    session.open("a.txt", "one\ntwo\nthree\n", [&](const auto& result) { opened = result.has_value(); });
    until([&] { return opened; });
    const TextPlace place{.line = 2, .column = 4};
    session.restore(place);
    until([&] {
      TEST_CHECK(session.place() == place);
      return session.text().rows().caretLine == 2 && session.text().settled();
    });
    TEST_CHECK(session.place() == place && !session.modified());

    // The text is taken over again meanwhile: it is a place in the one there is now.
    session.restore({.line = 0, .column = 1});
    session.goTo(0); // without a view there is nowhere to go, but the place counts no more
    TEST_CHECK((session.place() == place));
    EngineEditSession other(incant::Engine::shared(program()).value());
    opened = false;
    other.open("a.txt", "one\ntwo\nthree\n", [&](const auto& result) { opened = result.has_value(); });
    until([&] { return opened; });
    other.restore(place);
    other.reload("one\n\u00E4\u00E4\nlonger than before\n");
    until([&] { return other.text().rows().caretLine == 2 && other.text().settled(); });
    TEST_CHECK(other.place() == place);

    // Where the caret was put before counts, and one that cannot be found is given up.
    EngineEditSession moved(incant::Engine::shared(program()).value());
    opened = false;
    moved.open("a.txt", "one\ntwo\nthree\n", [&](const auto& result) { opened = result.has_value(); });
    until([&] { return opened; });
    moved.restore({.line = 1, .column = 1});
    until([&] { return moved.text().rows().caretLine == 1 && moved.text().settled(); });
    moved.restore(place);
    until([&] { return moved.place() != place && moved.text().settled(); });
    TEST_CHECK((moved.place() == TextPlace{.line = 1, .column = 1}));
    const EngineChoice choice;
    const Files files;
    constexpr int kRead = 33;
    useFailingEngine(files, kRead, 1, incant::FailureReason::Refused);
    EngineEditSession failing(incant::Engine::shared(program()).value());
    opened = false;
    failing.open("a.txt", "text", [&](const auto& result) { opened = result.has_value(); });
    until([&] { return opened; });
    failing.restore(place);
    until([&] { return failing.place() != place; });
    TEST_CHECK((failing.place() == TextPlace{}));
  }

  // The slot frees the view, as when another folder is shown: the text stays, and nobody asks the view any more.
  void outlivesItsView(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "one\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("x");
    rig.settle();
    rig.slot().clear();
    rig.editor->setCompletesWhileTyping(true);
    rig.editor->setMarksChanges(true);
    TEST_CHECK(!rig.editor->textFocused() && rig.editor->gate().editing());
    rig.frames([&] { return rig.slot().content() != nullptr; });
    rig.click(rig.slot().saveButton());
    rig.frames([&] { return files.read("a.txt") == "xone\n"; });
  }

  // A file opens again where it was left, however it was left.
  void opensWhereItWasLeft(::test::SceneCapture& capture) {
    const Files files;
    std::string text;
    for (int i = 0; i < 300; ++i) {
      text += std::format("l\u00EDne {}\n", i);
    }
    files.write("a.txt", text);
    files.write("b.txt", "one\ntwo\n");
    TextPlaceService places(files.temp.path() / "places.toml");
    const auto at = [&](std::string_view name) {
      return places.lookup(Location::fromPath((files.folder / name).native()));
    };
    const auto line = [&](int number) {
      return static_cast<std::uint32_t>(text.find(std::format(" {}\n", number))) + 1;
    };
    const auto stop = [](EngineRig& rig) {
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
    };
    places.setEnabled(true);
    const auto rest = [&] {
      while (places.busy()) {
        Rig::pump();
      }
    };
    rest();
    {
      EngineRig rig(files, capture);
      rig.editor->setPlaces(&places);
      rig.edit("a.txt");
      TEST_CHECK(caretOf(rig) == 0);
      view(rig)->goTo(line(200));
      rig.settle();
      TEST_CHECK(!at("a.txt")); // nothing is kept while it is edited
      stop(rig);
      TEST_CHECK((at("a.txt") == TextPlace{.line = 200, .column = 6}));
      rig.edit("a.txt");
      rig.frames([&] { return rig.settled() && caretOf(rig) == line(200); });
      TEST_CHECK(view(rig)->scrollY() > 0);
      TEST_CHECK(!rig.bar().unsaved && command(rig, "Go Back") == nullptr);
      // Scrolled away from the caret, it is still the caret's place that counts.
      view(rig)->goTo(line(150));
      rig.settle();
      view(rig)->scrollToLine(0);
      rig.settle();
      stop(rig);
      TEST_CHECK((at("a.txt") == TextPlace{.line = 150, .column = 6}));
      // Left before it is there again, it keeps the place it had.
      rig.visit("a.txt");
      rig.click(rig.slot().enableEditingButton());
      rig.frames([&] { return view(rig) != nullptr; });
      rig.editor->keepPlace();
      TEST_CHECK((at("a.txt") == TextPlace{.line = 150, .column = 6}));
      rig.frames([&] { return rig.settled() && caretOf(rig) == line(150); });
      stop(rig);
      // A place that was asked for comes first, also the start.
      rig.edit("b.txt");
      rig.editor->goTo(Location::fromPath((files.folder / "a.txt").native()), 0);
      rig.arrive("a.txt");
      rig.idle();
      TEST_CHECK(caretOf(rig) == 0);
      view(rig)->goTo(line(20));
      rig.settle();
      stop(rig);
      rig.edit("b.txt");
      rig.editor->goTo(Location::fromPath((files.folder / "a.txt").native()), line(7));
      rig.arrive("a.txt");
      TEST_CHECK(caretOf(rig) == line(7));
      // The page goes with the file, and with what is not saved.
      rig.type("X");
      rig.settle();
    }
    TEST_CHECK((at("a.txt") == TextPlace{.line = 7, .column = 7}) && !at("b.txt"));
    {
      // The file is another one by now: inside a character, past the end of the line, past the end of the text.
      const auto expect = [&](TextPlace place, std::string_view now, std::uint32_t caret) {
        places.leave(Location::fromPath((files.folder / "a.txt").native()), place);
        files.write("a.txt", now);
        EngineRig rig(files, capture);
        rig.editor->setPlaces(&places);
        rig.edit("a.txt");
        rig.frames([&] { return rig.settled() && caretOf(rig) == caret; });
        rig.idle();
        TEST_CHECK(caretOf(rig) == caret && !rig.editor->unsaved());
      };
      expect({.line = 1, .column = 2}, "a\nb\u00EDc\n", 3);
      expect({.line = 0, .column = 9}, "abc\ndef\n", 3);
      expect({.line = 9, .column = 1}, "abc\ndef", 7);
      expect({.line = 9, .column = 1}, "", 0);
    }
    // Without the places a file opens at its start.
    files.write("a.txt", text);
    places.leave(Location::fromPath((files.folder / "a.txt").native()), {.line = 3, .column = 0});
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    TEST_CHECK(caretOf(rig) == 0);
    rest();
  }

  // Undone, a file taken over again has the line breaks and the byte order mark it had.
  void undoesAReload() {
    const std::string before = "\xEF\xBB\xBFone\r\ntwo\r\n";
    incant::EditedText text(incant::Engine::shared(program()).value());
    bool opened = false;
    text.open("a.txt", before, [&](const auto& refusal) { opened = !refusal; });
    until([&] { return opened; });
    const auto bytes = [&] {
      std::optional<std::string> given;
      text.content([&](auto content) { given = content.value(); });
      until([&] { return given.has_value(); });
      return *given;
    };
    text.reload("three\n");
    TEST_CHECK(bytes() == "three\n" && !text.modified());
    text.edit(incant::request::undo());
    TEST_CHECK(bytes() == before && text.modified());
  }

  // The text of a failed engine goes to a new file, and the edited one stays as it is.
  // The setting reaches a file that is edited already, and one that is opened later.
  void offersNames(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "let total = 1;\n");
    files.write("b.rs", "let other = 1;\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    TEST_CHECK(rig.key(XKB_KEY_space, KeyMod::Ctrl)); // which marks a file while the list has the keyboard
    rig.frames([&] { return view(rig)->names() != nullptr; });
    TEST_CHECK(rig.key(XKB_KEY_Escape) && view(rig)->names() == nullptr && rig.bar().editing);
    rig.editor->setCompletesWhileTyping(true);
    rig.type("t");
    rig.frames([&] { return view(rig)->names() != nullptr; });
    TEST_CHECK(!view(rig)->names()->marked());
    rig.editor->setCompletesWhileTyping(false);
    TEST_CHECK(view(rig)->names() == nullptr);
    rig.type("o");
    rig.idle();
    TEST_CHECK(view(rig)->names() == nullptr);
    rig.saveKeys();
    rig.editor->setCompletesWhileTyping(true);
    rig.click(rig.slot().stopEditingButton());
    rig.frames([&] { return rig.offered(); });
    rig.edit("b.rs");
    rig.type("o");
    rig.frames([&] { return view(rig)->names() != nullptr; });
    TEST_CHECK(view(rig)->names()->item(0).text == "other");
  }

  // F2 in the text, and the chosen places renamed in: the edited text first, unsaved, then the other files on disk.
  struct Renames {
    std::vector<ProjectRename::Told> told;
    int ends = 0;

    // At the name under the caret, in the text and in these files, each of which begins with it.
    void start(EngineRig& rig, std::vector<std::uint32_t> own, const std::vector<std::string>& others) {
      RenameChoice choice{.to = "sum", .own = std::move(own), .root = rig.files.folder, .files = {}};
      for (const auto& name : others) {
        const auto identity = projectFileIdentity(rig.files.folder, name);
        TEST_CHECK(identity.has_value());
        choice.files.push_back({.name = name, .identity = *identity, .starts = {0}});
      }
      rig.renaming->start(
          rig.renaming->places.name, std::move(choice),
          {.told = [this](const auto& file) { told.push_back(file); }, .ended = [this] { ++ends; }}
      );
    }
  };

  void renamesInTheProject(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "total + total;\n");
    files.write("b.rs", "total;\n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    const auto ask = [&] {
      rig.renaming.reset();
      TEST_CHECK(rig.key(XKB_KEY_F2)); // which renames the file while the list has the keyboard
      rig.frames([&] { return rig.renaming.has_value(); });
      TEST_CHECK(rig.renaming->places.name == "total" && rig.renaming->places.places.size() == 2);
    };
    ask();
    {
      Renames renames;
      renames.start(rig, {8, 0}, {"b.rs"});
      TEST_CHECK(rig.editor->renaming() && rig.editor->savingIn(Location::fromPath(files.folder.native())));
      TEST_CHECK(rig.editor->saving() && !rig.editor->gate().saving()); // the page waits
      rig.renaming.reset();
      (void)rig.key(XKB_KEY_F2); // one after the other
      rig.frames([&] { return renames.ends > 0 && !rig.editor->renaming(); });
      TEST_CHECK(!rig.renaming && !rig.editor->saving());
      TEST_CHECK(renames.told.size() == 2 && renames.told[0].name == "a.rs" && renames.told[0].changed);
      TEST_CHECK(renames.told[1].name == "b.rs" && renames.told[1].changed);
      TEST_CHECK(files.read("a.rs") == "total + total;\n" && files.read("b.rs") == "sum;\n" && rig.editor->unsaved());
      (void)rig.key('z', KeyMod::Ctrl); // both places in one step
      rig.settle();
      TEST_CHECK(!rig.editor->unsaved());
      (void)rig.key('z', KeyMod::Ctrl | KeyMod::Shift);
      rig.saveKeys();
      TEST_CHECK(files.read("a.rs") == "sum + sum;\n");
      (void)rig.key('z', KeyMod::Ctrl);
      rig.saveKeys();
    }
    // The text changed after its places were listed: nothing changes, there or in the other file.
    files.write("b.rs", "total;\n");
    ask();
    {
      rig.type(" ");
      Renames renames;
      renames.start(rig, {8, 0}, {"b.rs"});
      rig.frames([&] { return renames.ends > 0; });
      TEST_CHECK(renames.told.size() == 2 && !renames.told[0].changed && !renames.told[1].changed);
      rig.saveKeys();
      TEST_CHECK(files.read("a.rs") == " total + total;\n" && files.read("b.rs") == "total;\n");
      (void)rig.key('z', KeyMod::Ctrl);
      rig.saveKeys();
    }
    // Places that do not hold the name are refused by the engine, and nothing changes.
    (void)rig.key(XKB_KEY_Home, KeyMod::Ctrl);
    ask();
    {
      Renames renames;
      renames.start(rig, {1}, {"b.rs"});
      rig.frames([&] { return renames.ends > 0; });
      TEST_CHECK(!renames.told[0].changed && !renames.told[1].changed && files.read("b.rs") == "total;\n");
      TEST_CHECK(!rig.editor->unsaved());
    }
    // Nobody listens any more: the bar says what became of it.
    ask();
    {
      Renames renames;
      renames.start(rig, {0}, {"b.rs"});
      rig.renaming->stop();
      rig.frames([&] { return !rig.editor->renaming(); });
      TEST_CHECK(renames.told.empty() && renames.ends == 0 && files.read("b.rs") == "total;\n");
      TEST_CHECK(rig.bar().notice.starts_with("Changed: 1") && rig.bar().notice.contains("b.rs"));
    }
  }

  // Chosen in one file, the places are not those of another one that is edited by then, whatever is in it.
  void renamesOnlyInTheFileAskedFor(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.rs", "total;\n");
    files.write("b.rs", "total;\n");
    files.write("c.rs", "total;\n");
    EngineRig rig(files, capture);
    for (const bool own : {true, false}) {
      rig.edit("a.rs");
      rig.renaming.reset();
      TEST_CHECK(rig.key(XKB_KEY_F2));
      rig.frames([&] { return rig.renaming.has_value(); });
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return !rig.editor->gate().editing(); });
      rig.edit("b.rs");
      Renames renames;
      renames.start(rig, own ? std::vector<std::uint32_t>{0} : std::vector<std::uint32_t>{}, {"c.rs"});
      TEST_CHECK(renames.ends == 1 && renames.told.empty() && !rig.editor->renaming());
      rig.settle();
      TEST_CHECK(!rig.editor->unsaved() && files.read("c.rs") == "total;\n");
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return !rig.editor->gate().editing(); });
    }
  }

  // The page or the engine goes while files are renamed in: each is the old one or the new one.
  void renamesUntilTheEnd(::test::SceneCapture& capture) {
    for (const bool kills : {false, true}) {
      for (const std::size_t after : {0, 2}) {
        const Files files;
        files.write("a.rs", "total\n");
        std::vector<std::string> others;
        for (int i = 0; i < 12; ++i) {
          others.push_back(std::format("f{}.rs", i));
          files.write(others.back(), "total;\n");
        }
        Renames renames;
        {
          EngineRig rig(files, capture);
          rig.edit("a.rs");
          TEST_CHECK(rig.key(XKB_KEY_F2));
          rig.frames([&] { return rig.renaming.has_value(); });
          renames.start(rig, {0}, others);
          rig.until([&] { return renames.told.size() >= after; });
          if (kills) {
            // The editor's own engine: before its answer nothing else changes, after it the others have theirs.
            TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
            rig.until([&] { return renames.ends > 0; });
            TEST_CHECK(renames.told.size() == 13);
          }
        }
        waitForBackgroundJobs();
        const auto told = renames.told.size();
        Rig::pump();
        TEST_CHECK(renames.told.size() == told);
        for (const auto& name : others) {
          TEST_CHECK(files.read(name) == "total;\n" || files.read(name) == "sum;\n");
        }
        for (const auto& file : renames.told) {
          TEST_CHECK(file.name == "a.rs" || files.read(file.name) == (file.changed ? "sum;\n" : "total;\n"));
        }
        TEST_CHECK(files.read("a.rs") == "total\n");
      }
    }
  }

  // The .editorconfig beside the file is followed from when it is opened.
  void savesByTheEditorConfig(::test::SceneCapture& capture) {
    const Files files;
    files.write(".editorconfig", "[*]\ntrim_trailing_whitespace = true\n");
    files.write("a.rs", "total  \n");
    EngineRig rig(files, capture);
    rig.edit("a.rs");
    rig.type("x");
    rig.saveKeys();
    TEST_CHECK(files.read("a.rs") == "xtotal\n" && !rig.editor->unsaved());
  }

  // The width of a tab they give is the one drawn, wrapped or not.
  void drawsTabsByTheEditorConfig(::test::SceneCapture& capture) {
    for (const bool wraps : {false, true}) {
      const Files files;
      files.write(".editorconfig", "[*]\ntab_width = 7\n");
      files.write("a.rs", "first\n\ttotal\n");
      EngineRig rig(files, capture);
      rig.editor->setWraps(wraps, wraps);
      rig.edit("a.rs");
      const auto cells = [&] {
        const auto from = view(rig)->cellRect(1, 0);
        const auto to = view(rig)->cellRect(1, 1);
        return from && to ? (to->x - from->x) / from->width : 0;
      };
      rig.frames([&] { return std::abs(cells() - 7) < 0.01F; });
      rig.type("x"); // so that the text outlives its view
      rig.unmount();
      rig.mount();
      rig.frames([&] { return view(rig) != nullptr && std::abs(cells() - 7) < 0.01F; });
    }
  }

  // A formatter of the user's runs on its key and with a save. What went wrong is in the bar, and the save is made.
  void formatsWithTheUsersPrograms(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "text\n");
    EngineRig rig(files, capture);
    const auto formatter = [](const std::string& script, bool onSave) {
      return TextFormatters{{.files = {"*.txt"}, .command = {"sh", "-c", script}, .onSave = onSave}};
    };
    rig.edit("a.txt");
    const auto press = [&] { return rig.key(XKB_KEY_F, KeyMod::Ctrl | KeyMod::Shift); };
    TEST_CHECK(!press());
    rig.editor->setFormatters(formatter("tr a-z A-Z", false));
    TEST_CHECK(press());
    rig.frames([&] { return rig.editor->unsaved(); });
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "TEXT\n" && rig.bar().notice.empty());
    rig.editor->setFormatters(formatter("tr A-Z a-z", true));
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "xtext\n" && !rig.editor->unsaved() && rig.bar().notice.empty());
    rig.editor->setFormatters(formatter("cat; echo wrong >&2; exit 1", true));
    rig.type("X");
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt").contains('X') && !rig.editor->unsaved());
    TEST_CHECK(rig.bar().notice.starts_with("Saved as it was") && rig.bar().notice.contains("wrong"));
    // The first of two saves may be listed after the second. That is no change from elsewhere, for which what the bar
    // says would go.
    for (int i = 0; i < 8; ++i) {
      rig.type("X");
      rig.saveKeys();
      rig.type("X");
      rig.saveKeys();
      rig.idle();
      TEST_CHECK(rig.bar().notice.starts_with("Saved as it was"));
    }
    // The two keys at once: the save ends, and the file can be left.
    rig.editor->setFormatters(formatter("tr a-z A-Z", true));
    rig.type("y");
    const auto offer = [&](std::uint32_t sym, std::uint32_t modifiers) {
      return rig.editor->key({.sym = sym, .utf32 = 0, .modifiers = modifiers, .pressed = true, .preedit = false});
    };
    TEST_CHECK(offer('s', KeyMod::Ctrl) && offer(XKB_KEY_F, KeyMod::Ctrl | KeyMod::Shift));
    rig.frames([&] { return !rig.editor->saving(); });
    TEST_CHECK(files.read("a.txt").contains('Y') && !rig.editor->unsaved());
    // A drive waits for the program, which is in a folder of it.
    const auto here = Location::fromPath(files.folder.native());
    rig.editor->setFormatters(formatter("sleep 0.2; tr A-Z a-z", false));
    TEST_CHECK(!rig.editor->savingIn(here) && press() && rig.editor->savingIn(here));
    TEST_CHECK(!rig.editor->savingIn(Location::fromPath(files.home.native())) && !rig.editor->saving());
    rig.frames([&] { return !rig.editor->savingIn(here); });
    rig.frames([&] { return rig.editor->unsaved(); });
  }

  void rescuesBesideTheFile(::test::SceneCapture& capture) {
    const std::string real = program();
    const Files files;
    useFailingEngine(files, kType, 2, incant::FailureReason::Document);
    files.write("a.txt", "text");
    files.write("a (rescued).txt", "someone's");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.settle();
    rig.type("2");
    rig.frames([&] { return view(rig) != nullptr && !rig.bar().notice.empty() && rig.editor->unsaved(); });
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
    rig.type("3"); // taken and dropped
    rig.saveKeys();
    TEST_CHECK(files.read("a.txt") == "text" && files.read("a (rescued).txt") == "someone's");
    TEST_CHECK(files.read("a (rescued 2).txt") == "kept\n" && !rig.editor->unsaved());
    TEST_CHECK(rig.bar().notice.contains("a (rescued 2).txt"));
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
  }

  // A copy is named like the file as far as the folder's limit lets it, and goes elsewhere when it cannot be beside.
  void namesRescuedCopies() {
    const Files files;
    const auto elsewhere = files.home / "luciole/rescued";
    const auto write = [&](const std::string& name) {
      return writeRescuedCopy(Location::fromPath((files.folder / name).native()), "text", elsewhere);
    };
    TEST_CHECK(write("a.txt")->path == files.folder / "a (rescued).txt" && write("a.txt")->notBeside.empty());
    const auto name = [&](const std::string& of) {
      const auto copy = write(of).value();
      TEST_CHECK(copy.notBeside.empty() && files.read(copy.path.filename().native()) == "text");
      return copy.path.filename().native();
    };
    const auto many = [](std::string_view character, int count) {
      std::string out;
      for (int i = 0; i < count; ++i) {
        out += character;
      }
      return out;
    };
    // 255 bytes at most: ten are the mark's and four the extension's.
    TEST_CHECK(name(many("a", 246) + ".txt") == many("a", 241) + " (rescued).txt");
    TEST_CHECK(name(many("a", 246) + ".txt") == many("a", 239) + " (rescued 2).txt");
    TEST_CHECK(name(many("\u00E9", 123) + ".txt") == many("\u00E9", 120) + " (rescued).txt"); // no half of a letter
    TEST_CHECK(name(many("\U0001F600", 62) + ".x") == many("\U0001F600", 60) + " (rescued).x");
    TEST_CHECK(name(many("\xE9", 250) + ".txt") == many("\xE9", 241) + " (rescued).txt"); // any bytes are a name
    TEST_CHECK(name(many("\x80", 250) + ".txt") == many("\x80", 241) + " (rescued).txt");
    TEST_CHECK(name("a." + many("b", 250)) == "a (rescued)." + many("b", 121));
    if (::geteuid() == 0) {
      return;
    }
    TEST_CHECK(::chmod(files.folder.c_str(), 0500) == 0);
    const auto first = write("c.txt");
    const auto second = write("c.txt");
    TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
    TEST_CHECK(first->path == elsewhere / "c (rescued).txt" && second->path == elsewhere / "c (rescued 2).txt");
    TEST_CHECK(!first->notBeside.empty() && files.read(first->path.native()) == "text");
    TEST_CHECK(
        (std::filesystem::status(first->path).permissions() & std::filesystem::perms::all)
        == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write)
    );
    // With nowhere to write to, the reason is the one of the file's folder.
    const auto nowhere = writeRescuedCopy(Location::fromPath("/nowhere/a.txt"), "text", files.write("file", ""));
    TEST_CHECK(!nowhere && nowhere.error() == std::strerror(ENOENT));
  }

  // The same through the editor, which says where the text is.
  void rescuesElsewhere(::test::SceneCapture& capture) {
    const EngineChoice choice;
    const Files files;
    useFailingEngine(files, kType, 1, incant::FailureReason::Document);
    files.write("a.txt", "text");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
    TEST_CHECK(::chmod(files.folder.c_str(), 0500) == 0);
    rig.saveKeys();
    TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
    const auto copy = stateHome() / "luciole/rescued/a (rescued).txt";
    TEST_CHECK(
        files.read(copy.native()) == "kept\n"
        && rig.bar().notice.starts_with("Your text is in ~/luciole/rescued/a (rescued).txt.") // before the reason
        && !rig.editor->unsaved()
    );
    TEST_CHECK(files.read("a.txt") == "text");
    std::filesystem::remove(copy);
  }

  // Leaving a file whose engine failed: the question says that Save writes a copy, and once it is written the editor
  // stays until the user has seen where the text is. No second copy comes of the next Save.
  void namesTheCopyBeforeClosing(::test::SceneCapture& capture) {
    const std::string real = program();
    for (const bool tab : {true, false}) {
      const Files files;
      useFailingEngine(files, kType, 2, incant::FailureReason::Document);
      files.write("a.txt", "text");
      files.write("b.txt", "other");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      rig.settle();
      rig.type("2");
      rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
      bool resumed = false;
      const auto leave = [&] {
        if (tab) {
          TEST_CHECK(!rig.editor->leave([&resumed] { resumed = true; }));
        } else {
          rig.select("b.txt");
        }
        rig.frames([&] { return rig.question.has_value(); });
      };
      const auto copies = [&] {
        return std::ranges::count_if(std::filesystem::directory_iterator(files.folder), [](const auto& entry) {
          return entry.path().filename().native().contains("(rescued");
        });
      };
      leave();
      TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.failed-on-file"));
      rig.answerSave();
      const auto told = i18n::tr("editing.engine.copy-saved-leaving", "name", "a (rescued).txt");
      TEST_CHECK(files.read("a (rescued).txt") == "kept\n" && files.read("a.txt") == "text");
      TEST_CHECK(rig.question && rig.question->sentence == told && rig.editor->gate().editing() && !resumed);
      if (tab) {
        rig.dismiss();
        rig.idle();
        // The close gives up, so what waited for it runs with the changes still unsaved.
        TEST_CHECK(!rig.question && resumed && rig.editor->gate().editing() && rig.editor->unsaved());
        resumed = false;
        TEST_CHECK(rig.bar().notice == i18n::tr("editing.engine.copy-saved", "name", "a (rescued).txt"));
        leave();
        TEST_CHECK(rig.question->sentence == told);
      }
      rig.answerSave();
      rig.frames([&] { return !rig.editor->gate().editing() && resumed == tab; });
      TEST_CHECK(!rig.question && copies() == 1 && files.read("a.txt") == "text");
      g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
    }
  }

  // The same when the tab is closed while the copy of a Ctrl+S is still being written, and when the engine fails while
  // the question is shown.
  void tellsOfTheCopyWhenTheLeaveComesFirst(::test::SceneCapture& capture) {
    const std::string real = program();
    {
      const Files files;
      useFailingEngine(files, kType, 1, incant::FailureReason::Document);
      files.write("a.txt", "text");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
      // Without a frame, so that the copy is still being written when the leave comes.
      TEST_CHECK(rig.route({.sym = 's', .utf32 = 0, .modifiers = KeyMod::Ctrl, .pressed = true, .preedit = false}));
      TEST_CHECK(rig.editor->saving());
      TEST_CHECK(!rig.editor->leave([] {}));
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.copy-saved-leaving", "name", "a (rescued).txt"));
    }
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
    const Files files;
    files.write("a.txt", "text\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.settle();
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(rig.question->sentence.empty() && rig.question->saves);
    TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
    rig.frames([&] { return rig.question->sentence == i18n::tr("editing.engine.text-lost"); });
    TEST_CHECK(!rig.question->saves); // the question that is open stops offering it
  }

  // A copy is written while keys wait behind a paste, and the file is left: the question that says where the copy is
  // comes once the keys are done, though they changed nothing.
  void tellsOfTheCopyWhenKeysWait(::test::SceneCapture& capture) {
    const std::string real = program();
    for (const bool stop : {false, true}) {
      const Files files;
      useFailingEngine(files, kType, 2, incant::FailureReason::Document);
      files.write("a.txt", "text");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      rig.settle();
      rig.type("2");
      rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
      rig.clipboard.hold = true;
      rig.clipboard.text = "Z";
      TEST_CHECK(rig.key('v', KeyMod::Ctrl) && rig.clipboard.waiting() == 1);
      rig.type("x");
      rig.press(rig.slot().saveButton()); // with no frame, the copy is still being written when the leave comes
      TEST_CHECK(rig.editor->saving());
      if (stop) {
        rig.press(rig.slot().stopEditingButton());
      } else {
        TEST_CHECK(!rig.editor->leave([] {}));
      }
      rig.frames([&] { return !rig.editor->saving(); });
      rig.idle();
      TEST_CHECK(!rig.question && rig.editor->gate().editing() && files.read("a (rescued).txt") == "kept\n");
      rig.clipboard.hold = false;
      rig.clipboard.answer();
      rig.idle();
      TEST_CHECK(rig.editor->gate().editing() && rig.question && rig.editor->unsaved());
      TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.copy-saved-leaving", "name", "a (rescued).txt"));
      rig.answerSave();
      rig.frames([&] { return !rig.editor->gate().editing(); });
      TEST_CHECK(files.read("a.txt") == "text" && !std::filesystem::exists(files.folder / "a (rescued 2).txt"));
      g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
    }
  }

  // The engine stops, or fails, while a save waits for the text, and there is a copy: what is said is what Save does
  // now, in the question, also one whose view is gone, and in the bar. The question's Save then saves.
  // The engine ends as the keys that waited are done: a paste arrives in a text whose engine fails or stops on it, or
  // never arrives. The question comes by itself, closing it keeps the text, and Save puts it beside the file.
  void asksWhenTheEngineEndsWhileKeysWait(::test::SceneCapture& capture) {
    const std::string real = program();
    enum class Keys { Finish, GivenUp };
    enum class End { Fails, Stops, StopsUncopied };
    for (const auto end : {End::Fails, End::Stops, End::StopsUncopied}) {
      for (const auto keys : {Keys::Finish, Keys::GivenUp}) {
        std::println("keys {} as the engine ends: {}", static_cast<int>(keys), static_cast<int>(end));
        const Files files;
        // Ends on the second edit: the paste's, or the one typed before it.
        useFailingEngine(files, kType, 2, end == End::Fails ? incant::FailureReason::Document : kEnds);
        files.write("a.txt", "text");
        EngineRig rig(files, capture);
        rig.editor->setCopyInterval(end == End::Stops ? std::chrono::milliseconds(20) : std::chrono::minutes(1));
        rig.edit("a.txt");
        rig.type("1");
        rig.settle();
        for (int i = 0; i < 200; ++i) {
          rig.frame();
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (keys == Keys::GivenUp) {
          rig.type("2");
          rig.idle();
        }
        rig.clipboard.hold = true;
        rig.clipboard.text = "Z";
        TEST_CHECK(rig.key('v', KeyMod::Ctrl) && rig.clipboard.waiting() == 1);
        rig.type("x");
        TEST_CHECK(!rig.editor->leave([] {}));
        TEST_CHECK(!rig.question);
        if (keys == Keys::Finish) {
          rig.clipboard.hold = false;
          rig.clipboard.answer();
        } else {
          const auto late = std::chrono::steady_clock::now() + std::chrono::seconds(20);
          while (!view(rig)->line().idle() && std::chrono::steady_clock::now() < late) { // the paste has its time
            rig.frame();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
        }
        rig.frames([&] { return rig.question.has_value(); });
        TEST_CHECK(rig.editor->unsaved() && rig.editor->gate().editing());
        rig.dismiss();
        rig.idle();
        TEST_CHECK(!rig.question && rig.editor->unsaved() && rig.editor->gate().editing());
        TEST_CHECK(!rig.editor->leave([] {}));
        rig.frames([&] { return rig.question.has_value(); });
        rig.answerSave();
        // Given up, the second edit is the one typed before the paste, so the engine has ended by now either way.
        if (end == End::StopsUncopied) {
          // Nothing of the text is left to write: the question says so and stays until No.
          TEST_CHECK(rig.question && !rig.question->sentence.empty() && rig.editor->unsaved());
          rig.chooseNo();
          rig.frames([&] { return !rig.editor->gate().editing(); });
          TEST_CHECK(files.read("a.txt") == "text" && !std::filesystem::exists(files.folder / "a (rescued).txt"));
          g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
          continue;
        }
        rig.frames([&] {
          if (rig.question) {
            rig.answerSave();
          }
          return !rig.editor->gate().editing();
        });
        TEST_CHECK(files.read("a.txt") == "text" && files.read("a (rescued).txt") == "kept\n");
        TEST_CHECK(!std::filesystem::exists(files.folder / "a (rescued 2).txt"));
        g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
      }
    }
  }

  void saysWhatSaveDoesAfterAStop(::test::SceneCapture& capture) {
    const std::string real = program();
    enum class Way { Question, WithoutView, CtrlS };
    for (const bool stops : {true, false}) {
      for (const auto way : {Way::Question, Way::WithoutView, Way::CtrlS}) {
        std::println("save after a {}: {}", stops ? "stop" : "failure", static_cast<int>(way));
        const Files files;
        useFailingEngine(files, kSave, 1, stops ? kEnds : incant::FailureReason::Document);
        files.write("a.txt", "text");
        EngineRig rig(files, capture);
        rig.editor->setCopyInterval(std::chrono::milliseconds(20));
        rig.edit("a.txt");
        rig.type("1");
        rig.settle();
        for (int i = 0; i < 200; ++i) {
          rig.frame();
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto says = [&](const std::string& sentence) {
          return sentence == i18n::tr(stops ? "editing.engine.stopped-with-copy" : "editing.engine.failed-on-file");
        };
        if (way != Way::CtrlS) {
          TEST_CHECK(!rig.editor->leave([] {}));
          rig.frames([&] { return rig.question.has_value(); });
          TEST_CHECK(rig.question->sentence.empty());
          if (way == Way::WithoutView) {
            rig.unmount();
          }
          rig.answerSave();
          TEST_CHECK(rig.question && says(rig.question->sentence));
          rig.answerSave();
          const auto told = i18n::tr("editing.engine.copy-saved-leaving", "name", "a (rescued).txt");
          TEST_CHECK(rig.question && rig.question->sentence == told);
          if (way == Way::Question) {
            rig.dismiss(); // stay: the text is still here, and the next leave asks afresh
            rig.idle();
            TEST_CHECK(!rig.question && rig.editor->gate().editing() && rig.editor->unsaved());
            TEST_CHECK(!rig.editor->leave([] {}));
            rig.frames([&] { return rig.question.has_value(); });
          }
          rig.answerSave();
          rig.frames([&] {
            if (rig.question) {
              rig.answerSave();
            }
            return !rig.editor->gate().editing();
          });
          TEST_CHECK(!std::filesystem::exists(files.folder / "a (rescued 2).txt"));
        } else {
          rig.saveKeys();
          TEST_CHECK(says(rig.bar().notice));
          rig.editor->heard(); // what was said of the engine's end goes with the next key
          TEST_CHECK(says(rig.bar().notice) && rig.editor->unsaved());
          rig.saveKeys();
          TEST_CHECK(!rig.editor->unsaved());
        }
        TEST_CHECK(files.read("a.txt") == "text" && files.read("a (rescued).txt") == "kept\n");
        g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
      }
    }
  }

  // Selects a file whose name shows differently, and opens it.
  void editNamed(EngineRig& rig, std::string_view name) {
    rig.select(name);
    rig.frame();
    rig.skew += WorkbenchPreview::kDwell;
    rig.frames([&] { return rig.offered(); });
    TEST_CHECK(rig.bar().enableAvailable);
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.editor->textFocused(); });
  }

  // The engine needs the name for the language only, so any name will do.
  void opensAnyName(::test::SceneCapture& capture) {
    const luciole::test::edit::NamesOfAnyBytes names;
    const Files files;
    const std::string name = "caf\xE9.py";
    files.write(name, "def one(): pass\n");
    files.write("b.py", "two = 2\n");
    EngineRig rig(files, capture);
    editNamed(rig, name);
    TEST_CHECK(view(rig) != nullptr);
    rig.type("#");
    rig.saveKeys();
    TEST_CHECK(files.read(name) == "#def one(): pass\n");
  }

  // One file the engine does not take, or ends on, opens in the built-in editor, which says why once; the others are
  // still the engine's.
  void passesOneFileOver(::test::SceneCapture& capture) {
    const EngineChoice choice;
    const std::vector<std::pair<std::string, std::string>> kinds{
        {"refused.txt", "failed"}, {"ends.txt", "the process ended"}
    };
    for (const auto& [name, reason] : kinds) {
      const Files files;
      useFailingEngine(files, kSave, 100, incant::FailureReason::Refused);
      files.write(name, "one\n");
      files.write("fine.txt", "two\n");
      EngineRig rig(files, capture);
      rig.visit(name);
      rig.click(rig.slot().enableEditingButton());
      rig.frames([&] { return rig.codeEditor() != nullptr && rig.codeEditor()->settled(); });
      TEST_CHECK(rig.bar().notice == i18n::tr("editing.engine.passed-over", "reason", reason));
      rig.type("X");
      rig.saveKeys();
      TEST_CHECK(files.read(name) == "Xone\n");
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
      rig.click(rig.slot().enableEditingButton());
      rig.frames([&] { return rig.codeEditor() != nullptr && rig.codeEditor()->settled(); });
      TEST_CHECK(rig.bar().notice.empty()); // told once
      rig.click(rig.slot().stopEditingButton());
      rig.frames([&] { return rig.offered(); });
      rig.edit("fine.txt");
      TEST_CHECK(view(rig) != nullptr);
    }
    // One the built-in editor does not take either.
    const Files files;
    useFailingEngine(files, kSave, 100, incant::FailureReason::Refused);
    std::string lines;
    while (lines.size() <= editing::kEditByteLimit) {
      lines += "a line of plain text\n";
    }
    files.write("refused.txt", lines);
    EngineRig rig(files, capture);
    rig.visit("refused.txt");
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return !rig.bar().reason.empty(); });
    TEST_CHECK(rig.bar().reason == i18n::tr("editing.engine.passed-over-large", "reason", "failed"));
    TEST_CHECK(!rig.editor->file());
  }

  // One line of a megabyte is shown, and opens in the text engine.
  void opensOneHugeLine(::test::SceneCapture& capture) {
    const Files files;
    files.write("line.txt", std::string(editing::kEditByteLimit + 1, 'a'));
    EngineRig rig(files, capture);
    rig.visit("line.txt");
    rig.click(rig.slot().enableEditingButton());
    rig.frames([&] { return rig.codeEditor() != nullptr || view(rig) != nullptr || !rig.bar().reason.empty(); });
    TEST_CHECK(view(rig) != nullptr);
  }

  // A file that was deleted meanwhile is written anew once that was agreed to.
  void writesADeletedFileAnew(::test::SceneCapture& capture, bool leaves) {
    const Files files;
    files.write("a.txt", "mine\n");
    files.write("b.txt", "other\n");
    TEST_CHECK(::chmod((files.folder / "a.txt").c_str(), 0640) == 0);
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    std::filesystem::remove(files.folder / "a.txt");
    if (leaves) {
      // The question about leaving says so, and its Save, pressed again, does it.
      TEST_CHECK(!rig.editor->leave([] {}));
      rig.frames([&] { return rig.question.has_value(); });
      rig.answerSave();
      TEST_CHECK(!std::filesystem::exists(files.folder / "a.txt") && !rig.question->replaces);
      TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.save-again-to-write"));
    } else {
      TEST_CHECK(rig.editor->key({.sym = 's', .utf32 = 0, .modifiers = KeyMod::Ctrl, .pressed = true}));
      rig.until([&] { return !rig.editor->saving(); });
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.question->replaces && rig.question->missing);
      TEST_CHECK(rig.question->sentence == i18n::tr("editing.engine.missing-sentence"));
      TEST_CHECK(!std::filesystem::exists(files.folder / "a.txt"));
    }
    rig.answerSave();
    TEST_CHECK(files.read("a.txt") == "1mine\n" && !rig.editor->unsaved());
    TEST_CHECK(
        (std::filesystem::status(files.folder / "a.txt").permissions() & std::filesystem::perms::all)
        == static_cast<std::filesystem::perms>(0640)
    );
  }

  // The bar under the text leaves it to the notice to say that the engine failed.
  void failsWhileFinding(::test::SceneCapture& capture) {
    const std::string real = program();
    const Files files;
    useFailingEngine(files, kFind, 1, incant::FailureReason::Document);
    files.write("a.txt", "text");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    TEST_CHECK(rig.key('f', KeyMod::Ctrl));
    rig.type("t");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
    TEST_CHECK(view(rig)->findBar()->outcome().empty() && !rig.editor->unsaved());
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
  }

  // An engine that ends before the first recovery copy: the bar says at once that the changes cannot be saved, and a
  // save writes nothing.
  void saysWhatIsLost(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "text\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    rig.settle();
    TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.text-lost"); });
    TEST_CHECK(!rig.bar().saveAvailable); // Save is not offered, and its key does nothing but say why
    rig.saveKeys();
    TEST_CHECK(rig.bar().notice == i18n::tr("editing.engine.text-lost") && rig.editor->unsaved());
    TEST_CHECK(files.read("a.txt") == "text\n" && !std::filesystem::exists(files.folder / "a (rescued).txt"));
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(!rig.question->saves && rig.question->sentence == i18n::tr("editing.engine.text-lost"));
    rig.dismiss();
    TEST_CHECK(rig.editor->unsaved());
  }

  // With no copy of the changes there is nothing to replace a changed file with: the question does not come, or goes.
  void offersNoReplaceOfLostText(::test::SceneCapture& capture) {
    const auto lost = i18n::tr("editing.engine.text-lost");
    for (const bool asked : {false, true}) {
      std::println("the engine stops with the question open: {}", asked);
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      rig.settle();
      files.write("a.txt", "theirs, longer\n");
      rig.frames([&] { return !rig.bar().notice.empty(); });
      auto& save = heldLooks[1];
      if (!asked) {
        save.hold(1);
      }
      TEST_CHECK(rig.key('s', KeyMod::Ctrl));
      rig.frames([&] { return asked ? rig.question.has_value() : save.waits.load(); });
      TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
      rig.frames([&] { return rig.bar().notice == lost; });
      const auto asks = rig.asks;
      save.goes = true;
      rig.frames([&] { return !rig.editor->saving(); });
      rig.idle();
      TEST_CHECK(!rig.question && rig.asks == asks);
      TEST_CHECK(rig.bar().notice == lost && !rig.bar().saveAvailable && rig.editor->unsaved());
      TEST_CHECK(files.read("a.txt") == "theirs, longer\n");
    }
  }

  // A copy that is written only after the engine stopped can still be saved.
  void savesACopyThatArrivesLate(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.editor->setCopyInterval(std::chrono::milliseconds(20));
    rig.edit("a.txt");
    heldCopy.hold(1);
    rig.type("1");
    rig.settle();
    rig.frames([&] { return heldCopy.waits.load(); });
    files.write("a.txt", "theirs, longer\n");
    rig.frames([&] { return !rig.bar().notice.empty(); });
    TEST_CHECK(rig.key('s', KeyMod::Ctrl));
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.text-lost"); });
    TEST_CHECK(!rig.question);
    heldCopy.goes = true;
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.stopped-with-copy"); });
    TEST_CHECK(rig.bar().saveAvailable);
    rig.saveKeys();
    TEST_CHECK(files.read("a (rescued).txt") == "1mine\n" && !rig.editor->unsaved());
    TEST_CHECK(files.read("a.txt") == "theirs, longer\n");
  }

  void framesFor(Rig& rig, std::chrono::milliseconds time) {
    const auto end = Clock::now() + time;
    while (Clock::now() < end) {
      rig.frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  // `change` is made to the file, and the editor has heard of what it left: the listing read the file, and the look for
  // what was asked about it ended.
  void heardOf(EngineRig& rig, const std::function<void()>& change) {
    auto& look = heldLooks[0];
    look.hold(2); // the listing reads the file first
    change();
    rig.frames([&] { return look.waits.load(); });
    look.goes = true;
    luciole::waitForBackgroundJobs();
    rig.frame();
  }

  // Replace, chosen while a leave waits for the question about leaving, answers that one too: no other question comes
  // unless the save finds something to ask about, or the text changed again meanwhile. It is for the version that the
  // question told of, also when the editor has heard of another one since.
  void replacesWhileLeaving(::test::SceneCapture& capture) {
    enum class Then : std::uint8_t { Saved, ThirdVersion, ThirdVersionHeard, ReturnedHeard, Typed };
    for (const auto then :
         {Then::Saved, Then::ThirdVersion, Then::ThirdVersionHeard, Then::ReturnedHeard, Then::Typed}) {
      std::println("replace while a leave waits: {}", static_cast<int>(then));
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      rig.edit("a.txt");
      rig.type("1");
      const bool returns = then == Then::ReturnedHeard;
      if (returns) {
        std::filesystem::remove(files.folder / "a.txt");
      } else {
        files.write("a.txt", "theirs, longer\n");
      }
      rig.saveKeys();
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.question->replaces && rig.question->missing == returns);
      rig.mayAsk = false; // as the page's while a dialog is open
      bool left = false;
      TEST_CHECK(!rig.editor->leave([&] { left = true; }));
      rig.frame();
      const auto third = [&] { files.write("a.txt", "theirs, a third version\n"); };
      if (then == Then::ThirdVersion) {
        third();
      } else if (then == Then::ThirdVersionHeard || returns) {
        rig.idle(); // what there was at the question is heard of first
        luciole::waitForBackgroundJobs();
        rig.idle();
        heardOf(rig, third);
      }
      const auto asks = rig.asks;
      const auto replace = rig.question->save;
      rig.mayAsk = true;
      replace();
      if (then == Then::Typed) {
        rig.type("2");
      }
      rig.frames([&] { return !rig.editor->saving(); });
      rig.idle();
      if (then == Then::Saved) {
        TEST_CHECK(rig.asks == asks && !rig.question && left && files.read("a.txt") == "1mine\n");
        continue;
      }
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.asks == asks + 1 && !rig.question->replaces && !left && rig.editor->unsaved());
      TEST_CHECK(
          then == Then::Typed ? files.read("a.txt") == "1mine\n"
                              : files.read("a.txt") == "theirs, a third version\n"
                  && rig.question->sentence
                      == i18n::tr(
                          returns ? "editing.engine.save-again-to-replace-returned"
                                  : "editing.engine.save-again-to-replace-newer"
                      )
      );
      rig.answerSave();
      TEST_CHECK(left && files.read("a.txt") == (then == Then::Typed ? "12mine\n" : "1mine\n"));
    }
  }

  // Once the file was replaced, the question about leaving, which stays for what was typed meanwhile, says no more that
  // the file changed.
  void forgetsTheChangeOnceSaved(::test::SceneCapture& capture) {
    const Files files;
    files.write("a.txt", "mine\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    rig.type("1");
    files.write("a.txt", "theirs, longer\n");
    bool left = false;
    TEST_CHECK(!rig.editor->leave([&] { left = true; }));
    rig.frames([&] { return rig.question.has_value(); });
    rig.answerSave();
    TEST_CHECK(rig.question && rig.question->sentence == i18n::tr("editing.engine.save-again-to-replace"));
    rig.question->save();
    rig.type("2"); // on its way while the text is saved
    rig.frames([&] { return !rig.editor->saving(); });
    rig.idle();
    TEST_CHECK(files.read("a.txt") == "1mine\n" && !left && rig.editor->unsaved());
    TEST_CHECK(rig.question && rig.question->sentence.empty());
    rig.answerSave();
    TEST_CHECK(left && files.read("a.txt") == "12mine\n");
  }

  // An edit of a.txt with a recovery copy of it, and the file changed on disk since.
  void changedWithACopy(EngineRig& rig, const Files& files) {
    rig.editor->setCopyInterval(std::chrono::milliseconds(20));
    rig.edit("a.txt");
    heldCopy.hold(1);
    rig.type("1");
    rig.settle();
    rig.frames([&] { return heldCopy.waits.load(); });
    heldCopy.goes = true;
    luciole::waitForBackgroundJobs();
    rig.frame(); // the session has the copy
    files.write("a.txt", "theirs, longer\n");
    rig.frames([&] { return !rig.bar().notice.empty(); });
  }

  void stopTheEngine(EngineRig& rig) {
    TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.stopped-with-copy"); });
  }

  // The engine stops while the save of a changed file runs: what is asked and said after it is what Save does then,
  // which is to write another file.
  void stopsUnderTheSave(::test::SceneCapture& capture) {
    const auto stopped = i18n::tr("editing.engine.stopped-with-copy");
    for (const bool leaving : {false, true}) {
      std::println("the engine stops under the save while leaving: {}", leaving);
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      changedWithACopy(rig, files);
      auto& save = heldLooks[1];
      if (leaving) {
        TEST_CHECK(!rig.editor->leave([] {}));
        rig.frames([&] { return rig.question.has_value(); });
        save.hold(1);
        rig.question->save();
      } else {
        save.hold(1);
        TEST_CHECK(rig.key('s', KeyMod::Ctrl));
      }
      rig.frames([&] { return save.waits.load(); });
      stopTheEngine(rig);
      const auto asks = rig.asks;
      save.goes = true;
      rig.frames([&] { return !rig.editor->saving(); });
      rig.idle();
      TEST_CHECK(rig.asks == asks && rig.editor->unsaved() && files.read("a.txt") == "theirs, longer\n");
      if (leaving) {
        TEST_CHECK(rig.question && rig.question->saves && rig.question->sentence == stopped);
        rig.answerSave();
        TEST_CHECK(rig.question && rig.question->sentence.contains("a (rescued).txt"));
      } else {
        TEST_CHECK(!rig.question && rig.bar().notice == stopped);
        rig.saveKeys();
        TEST_CHECK(!rig.editor->unsaved());
      }
      TEST_CHECK(files.read("a (rescued).txt") == "1mine\n" && files.read("a.txt") == "theirs, longer\n");
    }
  }

  // The engine stops while the question about replacing the file is open: it goes, as Save no longer replaces anything.
  // A leave that waits asks its own question, which says what Save does, also after further changes on disk.
  void withdrawsReplaceOnceStopped(::test::SceneCapture& capture) {
    const auto stopped = i18n::tr("editing.engine.stopped-with-copy");
    for (const bool leaving : {false, true}) {
      std::println("the engine stops with the replace question open, leaving: {}", leaving);
      const Files files;
      files.write("a.txt", "mine\n");
      EngineRig rig(files, capture);
      changedWithACopy(rig, files);
      rig.saveKeys();
      rig.frames([&] { return rig.question.has_value(); });
      TEST_CHECK(rig.question->replaces);
      if (leaving) {
        rig.mayAsk = false;
        TEST_CHECK(!rig.editor->leave([] {}));
        rig.frame();
      }
      const auto asks = rig.asks;
      TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
      rig.frames([&] { return !rig.question.has_value(); });
      rig.mayAsk = true;
      rig.idle();
      files.write("a.txt", "theirs, longer still\n");
      rig.idle();
      rig.idle();
      TEST_CHECK(rig.editor->unsaved());
      if (leaving) {
        TEST_CHECK(rig.asks == asks + 1 && rig.question && !rig.question->replaces && rig.question->saves);
        TEST_CHECK(rig.question->sentence == stopped);
        rig.dismiss();
        rig.idle();
        TEST_CHECK(rig.editor->unsaved());
      } else {
        TEST_CHECK(rig.asks == asks && !rig.question);
      }
      TEST_CHECK(rig.bar().notice == stopped);
      rig.saveKeys();
      TEST_CHECK(files.read("a (rescued).txt") == "1mine\n" && !rig.editor->unsaved());
      TEST_CHECK(files.read("a.txt") == "theirs, longer still\n");
      // Nothing that is heard of later takes the place of where the text is.
      files.write("a.txt", "theirs once more\n");
      rig.idle();
      rig.idle();
      TEST_CHECK(!rig.question && rig.bar().notice.contains("a (rescued).txt"));
    }
  }

  // Whether the sentence says, with a time to the second, that what was typed after it is missing.
  bool tellsWhatIsMissing(const std::string& sentence) {
    constexpr std::string_view kStart = "What you typed after ";
    const auto at = sentence.find(kStart);
    if (at == std::string::npos) {
      return false;
    }
    const std::string_view rest = std::string_view(sentence).substr(at + kStart.size());
    constexpr std::string_view kShape = "00:00:00 is missing.";
    if (rest.size() < kShape.size()) {
      return false;
    }
    for (std::size_t i = 0; i < kShape.size(); ++i) {
      const bool digit = kShape[i] == '0';
      if (digit ? std::isdigit(static_cast<unsigned char>(rest[i])) == 0 : rest[i] != kShape[i]) {
        return false;
      }
    }
    return true;
  }

  // The engine is killed after a copy: the bar, the question and the one that names the rescued file warn when text was
  // typed after that copy, and none of them does when the copy holds the last text.
  void saysWhatTheCopyMisses(::test::SceneCapture& capture) {
    for (const bool later : {true, false}) {
      std::println("typed after the copy: {}", later);
      const Files files;
      files.write("a.txt", "text\n");
      EngineRig rig(files, capture);
      rig.editor->setCopyInterval(std::chrono::minutes(1));
      rig.edit("a.txt");
      rig.type("1");
      rig.settle();
      framesFor(rig, std::chrono::seconds(6));
      if (later) {
        rig.type("2");
        rig.settle();
      }
      TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
      rig.frames([&] { return rig.bar().notice.contains("The text engine stopped."); });
      const auto right = [&](const std::string& sentence) {
        std::println("  said: {}", sentence);
        return later ? tellsWhatIsMissing(sentence) : !sentence.contains("missing");
      };
      TEST_CHECK(right(rig.bar().notice));
      TEST_CHECK(!rig.editor->leave([] {}));
      rig.frames([&] { return rig.question.has_value(); });
      rig.answerSave(); // at once, or after it has said what Save does
      if (rig.question && !rig.question->sentence.contains("a (rescued).txt")) {
        rig.answerSave();
      }
      TEST_CHECK(rig.question && rig.question->sentence.contains("a (rescued).txt") && right(rig.question->sentence));
      TEST_CHECK(rig.question->sentence.contains("Save again to close the editor."));
      TEST_CHECK(files.read("a (rescued).txt") == "1text\n");
      rig.dismiss();
      rig.idle();
      TEST_CHECK(rig.bar().notice.contains("a (rescued).txt") && right(rig.bar().notice));
    }
  }

  // Keys that waited behind a paste when the engine stopped were never sent: the copy holds all that the engine got,
  // and the bar and the questions say all the same that what was typed after it is missing. The paste is answered after
  // the stop, or not before the line gives it up.
  void saysThatWaitingKeysAreMissing(::test::SceneCapture& capture) {
    for (const bool answered : {true, false}) {
      std::println("the paste is answered: {}", answered);
      const Files files;
      files.write("a.txt", "text\n");
      EngineRig rig(files, capture);
      rig.editor->setCopyInterval(std::chrono::minutes(1));
      rig.edit("a.txt");
      rig.type("1");
      rig.settle();
      framesFor(rig, std::chrono::seconds(6));
      rig.clipboard.hold = true;
      rig.clipboard.text = "Z";
      TEST_CHECK(rig.key('v', KeyMod::Ctrl));
      rig.type("2");
      TEST_CHECK(rig.clipboard.waiting() == 1);
      TEST_CHECK(::kill(incant::Engine::shared(program()).value()->pid(), SIGKILL) == 0);
      rig.frames([&] { return rig.bar().notice.contains("The text engine stopped."); });
      std::println("  at the stop: {}", rig.bar().notice);
      TEST_CHECK(tellsWhatIsMissing(rig.bar().notice));
      if (answered) {
        rig.clipboard.hold = false;
        rig.clipboard.answer();
      }
      TEST_CHECK(!rig.editor->leave([] {}));
      if (!answered) {
        framesFor(rig, std::chrono::seconds(11)); // the line waits 10 s for the paste
      }
      rig.frames([&] { return rig.question.has_value(); });
      std::println("  asked: {}", rig.question->sentence);
      TEST_CHECK(tellsWhatIsMissing(rig.question->sentence));
      rig.answerSave();
      if (rig.question && !rig.question->sentence.contains("a (rescued).txt")) {
        rig.answerSave();
      }
      TEST_CHECK(rig.question && rig.question->sentence.contains("a (rescued).txt"));
      std::println("  written: {}", rig.question->sentence);
      TEST_CHECK(tellsWhatIsMissing(rig.question->sentence));
      TEST_CHECK(files.read("a (rescued).txt") == "1text\n");
      rig.dismiss();
      rig.idle();
      std::println("  bar after: {}", rig.bar().notice);
      TEST_CHECK(tellsWhatIsMissing(rig.bar().notice));
    }
  }

  // Whether the label has the lines for all of its text.
  bool shownWhole(Rig& rig, const Label& label) {
    const auto lines =
        rig.capture.renderer()
            .measureText(label.text(), label.fontSize(), label.font(), label.textWrapWidth(), 0, TextAlign::Start)
            .lineCount;
    return label.textMaxLines() == 0 || lines <= label.textMaxLines();
  }

  // A long name and a deep folder: the bar and the question have the whole name, the home folder as ~, a folder that is
  // shortened in its middle, and all of that is shown.
  void namesALongPlace(::test::SceneCapture& capture) {
    const EngineChoice choice;
    const Files files;
    useFailingEngine(files, kType, 1, incant::FailureReason::Document);
    const auto state = files.home / std::string(60, 'd') / std::string(60, 'e');
    std::filesystem::create_directories(state);
    g_setenv("XDG_STATE_HOME", state.c_str(), TRUE);
    const std::string name = std::string(196, 'n') + ".txt";
    const std::string copy = std::string(196, 'n') + " (rescued).txt";
    files.write(name, "text");
    EngineRig rig(files, capture);
    rig.width = 900;
    rig.height = 600;
    rig.edit(name);
    rig.type("1");
    rig.frames([&] { return rig.bar().notice == i18n::tr("editing.engine.failed-on-file"); });
    TEST_CHECK(!rig.editor->leave([] {}));
    rig.frames([&] { return rig.question.has_value(); });
    TEST_CHECK(::chmod(files.folder.c_str(), 0500) == 0);
    rig.answerSave();
    TEST_CHECK(::chmod(files.folder.c_str(), 0700) == 0);
    TEST_CHECK(rig.question.has_value());
    const auto right = [&](const std::string& sentence) {
      std::println("  said: {}", sentence);
      return sentence.contains(copy)
          && sentence.contains(" ~/ddd")
          && sentence.contains("…")
          && sentence.contains("eee/luciole/rescued/" + copy)
          && !sentence.contains(files.home.native());
    };
    TEST_CHECK(right(rig.question->sentence) && rig.question->sentence.ends_with("Save again to close the editor."));
    rig.dismiss();
    rig.idle();
    TEST_CHECK(right(rig.bar().notice) && shownWhole(rig, rig.slot().noticeLabel()));
    g_setenv("XDG_STATE_HOME", files.home.c_str(), TRUE);
  }

  std::string facts(const Rig& rig) { return rig.slot().factsLabel().text(); }

  // The facts line keeps its line count when the view or the file is left and the user stays, and after the file
  // changed on disk it has the new count or, for a text with changes of its own, none.
  void countsTheLinesOfTheFile(::test::SceneCapture& capture) {
    for (const bool engine : {true, false}) {
      const Files files;
      files.write("a.txt", "one\ntwo\nthree\n");
      files.write("b.txt", "other\n");
      EngineRig rig(files, capture);
      rig.editor->setUsesEngine(engine);
      const auto type = [&] {
        rig.type("1");
        if (engine) {
          rig.settle();
        }
      };
      if (engine) {
        rig.edit("a.txt");
      } else {
        rig.Rig::edit("a.txt");
      }
      rig.idle();
      TEST_CHECK(facts(rig).contains("3 lines"));
      type();
      rig.unmount(); // another view mode, and back
      rig.mount();
      rig.idle();
      rig.idle();
      TEST_CHECK(facts(rig).contains("3 lines"));
      rig.select("b.txt"); // another file, and the user stays
      rig.frames([&] { return rig.question.has_value(); });
      rig.dismiss();
      rig.idle();
      rig.idle();
      TEST_CHECK(rig.slot().nameLabel().text() == "a.txt" && facts(rig).contains("3 lines"));
      files.write("a.txt", "changed outside\n");
      rig.frames([&] { return facts(rig).contains("16 bytes") && !rig.bar().notice.empty(); });
      TEST_CHECK(!facts(rig).contains("line"));
    }
    const Files files;
    files.write("a.txt", "one\ntwo\nthree\n");
    EngineRig rig(files, capture);
    rig.edit("a.txt");
    files.write("a.txt", "changed outside\n");
    rig.frames([&] { return rig.settled() && view(rig)->lineCount() == 2 && facts(rig).contains("16 bytes"); });
    rig.idle();
    TEST_CHECK(facts(rig).contains("1 line") && !facts(rig).contains("3 lines"));
  }

  // Without an engine, and with one that does not work, the built-in editor opens.
  void fallsBack(::test::SceneCapture& capture) {
    const std::string real = program();
    for (const std::string& broken : {std::string("/nowhere/incant-engine"), std::string("/bin/false")}) {
      g_setenv("INCANT_ENGINE", broken.c_str(), TRUE);
      const Files files;
      files.write("a.txt", "text\n");
      EngineRig rig(files, capture);
      rig.visit("a.txt");
      rig.click(rig.slot().enableEditingButton());
      rig.frames([&] { return rig.codeEditor() != nullptr && rig.codeEditor()->settled(); });
      TEST_CHECK(rig.bar().notice.empty()); // which is said of a file the engine does not take
      rig.type("X");
      rig.saveKeys();
      TEST_CHECK(files.read("a.txt") == "Xtext\n");
    }
    g_setenv("INCANT_ENGINE", real.c_str(), TRUE);
    // The setting is off unless it is turned on.
    const Files files;
    files.write("a.txt", "text\n");
    Rig rig(files, capture, files.folder);
    rig.edit("a.txt");
    TEST_CHECK(rig.codeEditor() != nullptr);
  }

  // The engine runs while a text is edited and at no other time.
  void runsNoEngineWithoutAText(::test::SceneCapture& capture) {
    const auto running = [] {
      std::size_t count = 0;
      for (const auto& entry : std::filesystem::directory_iterator("/proc/self/task")) {
        std::ifstream children(entry.path() / "children");
        for (std::string pid; children >> pid;) {
          std::string name;
          std::ifstream("/proc/" + pid + "/comm") >> name;
          count += name.starts_with("incant-engine") ? 1 : 0;
        }
      }
      return count;
    };
    const Files files;
    files.write("a.txt", "text\n");
    until([&] { return running() == 0; });
    EngineRig rig(files, capture);
    rig.visit("a.txt");
    TEST_CHECK(running() == 0);
    rig.edit("a.txt");
    TEST_CHECK(running() == 1);
    rig.click(rig.slot().stopEditingButton());
    until([&] { return running() == 0; });
  }
} // namespace

int main(int argc, char** argv) {
  if (argc > 4 && std::string_view(argv[1]) == "--failing-engine") {
    return failingEngine(
        std::stoi(argv[2]), std::stoi(argv[3]), static_cast<incant::FailureReason>(std::stoi(argv[4]))
    );
  }
  if (const auto found = incant::findEngine(incant::EnginePlaces::fromProcess()); !found) {
    std::println("skipped, as there is no text engine: {}", found.error());
    return 77;
  }
  std::string reason;
  const auto capture = ::test::SceneCapture::create(reason);
  if (!capture) {
    std::println("skipped: {}", reason);
    return 77;
  }
  setPalette(luciole::test::tiles::testPalette());
  refusesOtherFiles();
  keepsAnUnansweredEdit();
  heedsReasons();
  undoesAReload();
  keepsThePlaceMeanwhile();
  keepsRecoveryCopies();
  namesRescuedCopies();
  savesTheCopyOfADeadEngine();
  timesCopiesByTheSize();
  copiesAsOftenAsTheSizeAllows(4);
  copiesAsOftenAsTheSizeAllows(std::size_t{2} * 1024 * 1024);
  copiesSoonAfterUnchangedAgain(false);
  copiesSoonAfterUnchangedAgain(true);
  if (::geteuid() == 0) {
    std::println("the preview's part is skipped: file permissions do not hold for root");
    return 0;
  }
  runsNoEngineWithoutAText(*capture);
  savesExactBytes(*capture);
  drawsInThePane(*capture);
  editsOtherEncodings(*capture);
  wrapsByTheKindOfText(*capture);
  listsWhatTheFileDeclares(*capture);
  goesToPlaces(*capture);
  redrawsForThePointer(*capture);
  asksBeforeReplacing(*capture);
  asksAgainAboutAThirdVersion(*capture);
  replacesTheQuestion(*capture);
  takesWhatTheFileHolds(*capture);
  losesNoneWhileReading(*capture);
  asksWhileLeaving(*capture);
  asksOnceTheLeaveIsOver(*capture);
  savesWhatWasOpened(*capture);
  ignoresALateLook(*capture);
  saysWhyItWasRefused(*capture);
  keepsTheTextWhenAWriteFails(*capture);
  findsInThePane(*capture);
  editsLargerFiles(*capture);
  outlivesItsView(*capture);
  opensWhereItWasLeft(*capture);
  offersWhatTheEngineCan(*capture);
  offersNames(*capture);
  renamesInTheProject(*capture);
  renamesOnlyInTheFileAskedFor(*capture);
  renamesUntilTheEnd(*capture);
  savesByTheEditorConfig(*capture);
  drawsTabsByTheEditorConfig(*capture);
  formatsWithTheUsersPrograms(*capture);
  rescuesBesideTheFile(*capture);
  rescuesElsewhere(*capture);
  namesTheCopyBeforeClosing(*capture);
  tellsOfTheCopyWhenTheLeaveComesFirst(*capture);
  tellsOfTheCopyWhenKeysWait(*capture);
  saysWhatSaveDoesAfterAStop(*capture);
  asksWhenTheEngineEndsWhileKeysWait(*capture);
  opensAnyName(*capture);
  passesOneFileOver(*capture);
  opensOneHugeLine(*capture);
  writesADeletedFileAnew(*capture, false);
  writesADeletedFileAnew(*capture, true);
  failsWhileFinding(*capture);
  saysWhatIsLost(*capture);
  offersNoReplaceOfLostText(*capture);
  savesACopyThatArrivesLate(*capture);
  replacesWhileLeaving(*capture);
  forgetsTheChangeOnceSaved(*capture);
  stopsUnderTheSave(*capture);
  withdrawsReplaceOnceStopped(*capture);
  saysWhatTheCopyMisses(*capture);
  saysThatWaitingKeysAreMissing(*capture);
  namesALongPlace(*capture);
  countsTheLinesOfTheFile(*capture);
  fallsBack(*capture);
  return 0;
}
