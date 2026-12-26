#include "app/page/editor_formatting.h"
#include "app/page/preview_edit_engine.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "temp_folder.h"

#include <chrono>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <vector>

// Formatting the edited text by the engine's rules and with a program of the user's, on a command and with a save: what
// is put in is one step to undo, an answer to a text that has changed is not, and a failure changes nothing.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole;
  using luciole::test::editor::MemoryClipboard;
  using luciole::test::engine::program;
  using luciole::test::engine::Rig;
  constexpr auto kFormat = KeyMod::Ctrl | KeyMod::Shift;

  struct Edited {
    luciole::test::TempFolder temp{"luciole-formatting"};
    std::unique_ptr<EngineEditSession> session;
    MemoryClipboard clipboard;
    std::unique_ptr<Node> view;
    std::vector<std::string> said;

    explicit Edited(const std::string& name, const std::string& bytes, const TextFormatters& formatters = {}) {
      auto engine = incant::Engine::start(*program());
      TEST_CHECK(engine.has_value());
      session = std::make_unique<EngineEditSession>(std::move(*engine));
      bool open = false;
      session->open(name, bytes, [&](auto result) { open = result.has_value(); });
      Rig::until([&] { return open; });
      session->formatWith(temp.path() / name, formatters);
      show();
    }
    ~Edited() { hide(); }
    Edited(const Edited&) = delete;
    Edited& operator=(const Edited&) = delete;

    void show() {
      view = session->makeView(
          clipboard,
          PreviewEditEvents{
              .edited = [] {},
              .saveRequested = [] {},
              .escape = [] {},
              .refused = [this](const std::string& sentence) { said.push_back(sentence); },
              .frameNeeded = [] {},
              .modifiers = [] { return 0U; },
          }
      );
    }
    void hide() {
      if (view) {
        session->dropView();
        view.reset();
      }
    }
    bool press() const {
      return session->key({.sym = XKB_KEY_F, .utf32 = 0, .modifiers = kFormat, .pressed = true, .preedit = false});
    }
    incant::EditedText& text() const { return const_cast<incant::EditedText&>(session->text()); }
    std::string content() const {
      std::optional<std::string> out;
      text().copy([&](auto bytes) { out = bytes.value_or("none"); });
      Rig::until([&] { return out.has_value(); });
      return *out;
    }
    // Until no program runs and every answer is there.
    void settle() const {
      Rig::until([&] { return !session->formatting()->running() && session->text().settled(); });
    }
    PreviewEditSession::SaveBytes save(const std::function<void()>& meanwhile = {}) const {
      std::optional<PreviewEditSession::SaveBytes> given;
      session->requestSave([&](PreviewEditSession::SaveBytes bytes) { given = std::move(bytes); });
      if (meanwhile) {
        meanwhile();
      }
      Rig::until([&] { return given.has_value(); });
      TEST_CHECK(given->bytes.has_value());
      session->saved(given->revision);
      settle();
      return std::move(*given);
    }
  };

  TextFormatters shell(const std::string& script, bool onSave = false) {
    return {{.files = {"*.txt", "*.json"}, .command = {"sh", "-c", script, "sh", "{file}"}, .onSave = onSave}};
  }

  void formatsByTheEngine() {
    Edited edited("a.json", "{\"a\":1}\n");
    TEST_CHECK(edited.press());
    edited.settle();
    TEST_CHECK(edited.content() == "{\n    \"a\": 1\n}\n" && edited.said.empty());
    edited.text().edit(incant::request::undo());
    TEST_CHECK(edited.content() == "{\"a\":1}\n");
    edited.text().edit(incant::request::insert("]"));
    (void)edited.press(); // which it refuses, with the reason
    edited.settle();
    TEST_CHECK(edited.content() == "]{\"a\":1}\n" && edited.said.size() == 1);
    // No rules, no key. A program makes one.
    Edited other("a.txt", "text\n");
    TEST_CHECK(!other.press());
    other.session->setFormatters(shell("tr a-z A-Z"));
    TEST_CHECK(other.press());
    other.settle();
    TEST_CHECK(other.content() == "TEXT\n");
    other.session->setFormatters({});
    TEST_CHECK(!other.press());
    other.hide();
    other.session->setFormatters(shell("cat"));
    other.show();
    TEST_CHECK(other.press());
  }

  void formatsWithAProgram() {
    Edited edited("a.json", "\xEF\xBB\xBFone\r\ntwo\r\n", shell("tr a-z A-Z; echo \"${1##*/}\""));
    edited.text().edit(incant::request::insert("x"));
    TEST_CHECK(edited.press()); // before the engine's own rules
    const std::vector<std::string> running{i18n::tr("editing.format.running")};
    TEST_CHECK(edited.said.empty() && edited.press()); // which is one too many, and says so
    edited.settle();
    TEST_CHECK(edited.content() == "\xEF\xBB\xBFXONE\r\nTWO\r\na.json\r\n" && edited.said == running);
    edited.text().edit(incant::request::undo());
    TEST_CHECK(edited.content() == "\xEF\xBB\xBFxone\r\ntwo\r\n"); // in one step
  }

  void changesNothingOnFailure() {
    for (const char* script : {"cat; exit 1", "cat >/dev/null", "printf '\\377'", "kill -9 $$"}) {
      Edited edited("a.txt", "text\n", shell(script));
      TEST_CHECK(edited.press());
      edited.settle();
      TEST_CHECK(edited.content() == "text\n" && !edited.session->modified());
      TEST_CHECK(edited.said.size() == 1 && edited.said.front().starts_with("Not formatted."));
    }
    // The text went on while the program ran.
    Edited edited("a.txt", "text\n", shell("sleep 0.3; tr a-z A-Z"));
    TEST_CHECK(edited.press());
    (void)edited.content();
    edited.text().edit(incant::request::insert("x"));
    edited.settle();
    TEST_CHECK(edited.content() == "xtext\n" && edited.said.size() == 1);
  }

  void formatsWithASave() {
    {
      // Only when the user switched that on, and only a changed text.
      Edited edited("a.txt", "text\n", shell("tr a-z A-Z"));
      edited.text().edit(incant::request::insert("x"));
      TEST_CHECK(edited.save().bytes == "xtext\n");
      edited.session->setFormatters(shell("tr a-z A-Z", true));
      TEST_CHECK(edited.save().bytes == "xtext\n");
      edited.text().edit(incant::request::insert("y"));
      const auto saved = edited.save();
      TEST_CHECK(saved.bytes == "XYTEXT\n" && saved.remark.empty() && !edited.session->modified());
    }
    {
      // A failure saves the text as it is and says so.
      Edited edited("a.txt", "text\n", shell("cat; echo 'line 1: no' >&2; exit 1", true));
      edited.text().edit(incant::request::insert("x"));
      const auto saved = edited.save();
      TEST_CHECK(saved.bytes == "xtext\n" && saved.remark.contains("line 1: no") && !edited.session->modified());
    }
    {
      // What is typed after the save key is not in the save, formatted or not.
      Edited edited("a.txt", "text\n", shell("sleep 0.3; tr a-z A-Z", true));
      edited.text().edit(incant::request::insert("x"));
      const auto saved = edited.save([&] { edited.text().edit(incant::request::insert("y")); });
      TEST_CHECK(saved.bytes == "xtext\n" && saved.remark.contains("changed"));
      TEST_CHECK(edited.session->modified() && edited.content() == "xytext\n");
    }
    {
      // The formatter is taken out of the settings while a save asks for the bytes.
      Edited edited("a.txt", "text\n", shell("tr a-z A-Z", true));
      edited.text().edit(incant::request::insert("x"));
      const auto saved = edited.save([&] { edited.session->setFormatters({}); });
      TEST_CHECK(saved.bytes == "xtext\n" && saved.remark.empty());
    }
    // A save goes before a command that still runs, and is not lost by one that comes.
    const luciole::test::TempFolder folder("luciole-formatting-first");
    const auto first = folder.path() / "first"; // made by the command's program, which would be done before the save's
    Edited edited(
        "a.txt", "text\n", shell("mkdir '" + first.native() + "' && sleep 0.3 || sleep 0.6; tr a-z A-Z", true)
    );
    edited.text().edit(incant::request::insert("x"));
    (void)edited.press();
    Rig::until([&] { return fs::exists(first); });
    TEST_CHECK(edited.save([&] { (void)edited.press(); }).bytes == "XTEXT\n");
    TEST_CHECK(edited.said.empty());
  }

  // A command that comes with a save, at once or a little later: the save ends, laid out when that is its part, and the
  // command does nothing, which is said when nothing is laid out for it.
  void savesWhateverIsPressed() {
    for (const bool onSave : {true, false}) {
      for (const int turns : {0, 1, 2, 3, 5, 10, 30}) {
        Edited edited("a.txt", "text\n", shell("sleep 0.05; tr a-z A-Z", onSave));
        edited.text().edit(incant::request::insert("x"));
        const auto saved = edited.save([&] {
          for (int turn = 0; turn < turns; ++turn) {
            Rig::pump();
          }
          TEST_CHECK(edited.press());
        });
        TEST_CHECK(saved.bytes == (onSave ? "XTEXT\n" : "xtext\n") && saved.remark.empty());
        if (edited.content() == "XTEXT\n") {
          TEST_CHECK(edited.said.empty()); // the save's work, or it had ended by then
        } else {
          TEST_CHECK(!onSave && edited.said == std::vector<std::string>{i18n::tr("editing.format.saving")});
        }
      }
    }
    {
      // The key at once with a save that takes the text as it is, when no answer is waited for.
      Edited edited("a.txt", "text\n", shell("tr a-z A-Z"));
      edited.text().edit(incant::request::insert("x"));
      Rig::until([&] { return edited.session->text().settled(); });
      TEST_CHECK(edited.save([&] { TEST_CHECK(edited.press()); }).bytes == "xtext\n");
      TEST_CHECK(edited.said == std::vector<std::string>{i18n::tr("editing.format.saving")});
    }
    // Whatever takes the program's place, who asked before hears of it.
    Edited edited("a.txt", "text\n", shell("sleep 0.3; tr a-z A-Z", true));
    edited.text().edit(incant::request::insert("x"));
    std::vector<PreviewEditSession::SaveBytes> given;
    const auto ask = [&] {
      edited.session->requestSave([&](PreviewEditSession::SaveBytes bytes) { given.push_back(std::move(bytes)); });
    };
    ask();
    Rig::until([&] { return edited.session->formatting()->running(); });
    ask();
    Rig::until([&] { return given.size() == 2; });
    TEST_CHECK(given[0].bytes == "xtext\n" && !given[0].remark.empty());
    TEST_CHECK(given[1].bytes == "XTEXT\n" && given[1].remark.empty());
    edited.settle();
    TEST_CHECK(edited.press()); // and the key works again
    edited.settle();
    TEST_CHECK(edited.said.empty());
  }

  // Some programs print what they did and end with 0, which must not become the file. The command puts it in, as the
  // text comes back with one key.
  void savesNoStatusLine() {
    std::string text;
    for (int i = 0; i < 30; ++i) {
      text += std::format("word{} of line\n", i);
    }
    Edited edited("a.txt", text, shell("cat >/dev/null; echo 'All done! 1 file reformatted.'", true));
    edited.text().edit(incant::request::insert("x"));
    const auto saved = edited.save();
    TEST_CHECK(saved.bytes == "x" + text && saved.remark.contains("sh gave"));
    TEST_CHECK(edited.press());
    edited.settle();
    TEST_CHECK(edited.content() == "All done! 1 file reformatted.\n" && edited.said.empty());
    edited.text().edit(incant::request::undo());
    TEST_CHECK(edited.content() == "x" + text);
  }

  // The mark is the document's: no program is given it, and one that writes it adds none.
  void keepsTheByteOrderMark() {
    const std::string script =
        "t=$(cat; echo .); m=$(printf '\\357\\273\\277'); "
        "case \"$t\" in \"$m\"*) echo given;; *) printf '%s%s' \"$m\" \"${t%.}\"; echo end;; esac";
    for (const bool marked : {true, false}) {
      const std::string mark = marked ? "\xEF\xBB\xBF" : "";
      Edited edited("a.txt", mark + "text\n", shell(script));
      TEST_CHECK(edited.press());
      edited.settle();
      TEST_CHECK(edited.content() == mark + "text\nend\n" && edited.said.empty());
    }
  }

  // The editor goes while the program runs, which goes with it.
  void endsAtAnyTime() {
    for (const bool saves : {false, true}) {
      for (const bool views : {false, true}) {
        const luciole::test::TempFolder folder("luciole-formatting-end");
        const auto pid = folder.path() / "pid";
        Edited edited("a.txt", "text\n", shell("echo $$ > '" + pid.native() + "'; exec sleep 100", true));
        edited.text().edit(incant::request::insert("x"));
        if (saves) {
          edited.session->requestSave([](const auto&) { TEST_CHECK(false); });
        } else {
          (void)edited.press();
        }
        int running = 0;
        Rig::until([&] {
          std::ifstream(pid) >> running;
          return running != 0;
        });
        if (views) {
          edited.hide(); // which alone ends nothing
          Rig::pump();
          TEST_CHECK(::kill(running, 0) == 0);
        }
        edited.hide();
        const auto start = std::chrono::steady_clock::now();
        edited.session.reset();
        waitForBackgroundJobs();
        Rig::pump();
        TEST_CHECK(::kill(running, 0) != 0);
        TEST_CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
      }
    }
    // The engine is killed meanwhile: a save still has the bytes it had.
    {
      Edited edited("a.txt", "text\n");
      // The engine takes nothing more by the time the laid out text comes, and is killed when that is asked back.
      edited.session->setFormatters(shell(std::format("kill -STOP {}; tr a-z A-Z", edited.session->enginePid()), true));
      edited.text().edit(incant::request::insert("x"));
      (void)edited.content();
      std::optional<PreviewEditSession::SaveBytes> given;
      edited.session->requestSave([&](PreviewEditSession::SaveBytes bytes) { given = std::move(bytes); });
      Rig::until([&] { return edited.session->formatting()->running(); });
      Rig::until([&] { return !edited.session->formatting()->running(); });
      TEST_CHECK(!given && edited.text().revision() > 1);
      TEST_CHECK(::kill(edited.session->enginePid(), SIGKILL) == 0);
      Rig::until([&] { return given.has_value(); });
      TEST_CHECK(given->bytes == "xtext\n");
    }
    Edited edited("a.txt", "text\n", shell("sleep 0.3; tr a-z A-Z", true));
    edited.text().edit(incant::request::insert("x"));
    std::optional<PreviewEditSession::SaveBytes> given;
    edited.session->requestSave([&](PreviewEditSession::SaveBytes bytes) { given = std::move(bytes); });
    (void)edited.content();
    (void)edited.content();
    TEST_CHECK(::kill(edited.session->enginePid(), SIGKILL) == 0);
    Rig::until([&] { return given.has_value(); });
    TEST_CHECK(given->bytes == "xtext\n" && !given->remark.empty());
  }

  // A text of 20,000 lines, and one very long line.
  void growsWithTheText() {
    for (const bool oneLine : {false, true}) {
      std::string bytes;
      for (int i = 0; i < 20'000; ++i) {
        bytes += oneLine ? "text of a line, " : "text of a line\n";
      }
      Edited edited("a.txt", bytes, shell("tr a-z A-Z"));
      const auto start = std::chrono::steady_clock::now();
      TEST_CHECK(edited.press());
      edited.settle();
      const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
      std::println("{}: {}", oneLine ? "one line" : "20,000 lines", took);
      TEST_CHECK(edited.content().starts_with("TEXT OF A LINE") && edited.said.empty());
    }
  }
} // namespace

int main() {
  if (!program()) {
    return 77;
  }
  formatsByTheEngine();
  formatsWithAProgram();
  changesNothingOnFailure();
  formatsWithASave();
  savesWhateverIsPressed();
  savesNoStatusLine();
  keepsTheByteOrderMark();
  endsAtAnyTime();
  growsWithTheText();
  return 0;
}
