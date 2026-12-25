#include "app/page/editor_config.h"
#include "app/page/preview_edit_engine.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "temp_folder.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

// The .editorconfig files of a project: which are read, what keeps all of them from counting, and what a save does to
// the text because of them.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole;
  using luciole::test::engine::program;
  using luciole::test::engine::Rig;

  struct Tree {
    luciole::test::TempFolder temp{"luciole-style"};
    fs::path root = temp.path() / "project";
    Tree() { fs::create_directories(root); }

    fs::path write(const fs::path& name, std::string_view bytes) const {
      fs::create_directories((root / name).parent_path());
      std::ofstream(root / name, std::ios::binary) << bytes;
      return root / name;
    }
  };

  std::vector<std::string> paths(const fs::path& file) {
    const auto read = readEditorConfigs(file, CancelToken{});
    TEST_CHECK(read.has_value());
    std::vector<std::string> out;
    for (const auto& config : *read) {
      out.push_back(config.path);
    }
    return out;
  }

  void readsUpToTheRoot() {
    const Tree tree;
    const auto file = tree.write("a/b/c.rs", "");
    std::ofstream(tree.temp.path() / ".editorconfig") << "outside";
    tree.write(".editorconfig", "top");
    tree.write("a/b/.editorconfig", "own");
    // Without a repository, only the file's own folder.
    TEST_CHECK(paths(file) == std::vector<std::string>{"c.rs"});
    fs::create_directory(tree.root / ".git");
    TEST_CHECK((paths(file) == std::vector<std::string>{"c.rs", "a/b/c.rs"}));
    TEST_CHECK(readEditorConfigs(file, CancelToken{})->back().content == "top");
  }

  void countsNoneWhenOneCannotBeRead() {
    const Tree tree;
    fs::create_directory(tree.root / ".git");
    const auto file = tree.write("a/c.rs", "");
    tree.write("a/.editorconfig", "own");
    const auto top = tree.root / ".editorconfig";
    fs::create_directory(top);
    TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    fs::remove(top);
    TEST_CHECK(::mkfifo(top.c_str(), 0600) == 0); // which must not be waited for
    TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    fs::remove(top);
    fs::create_symlink(".editorconfig", top);
    TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    fs::remove(top);
    tree.write(".editorconfig", std::string_view("[*]\0", 4));
    TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    // Together they may have 256 KiB.
    tree.write(".editorconfig", std::string(kEditorConfigBytes - 3, '#'));
    TEST_CHECK(paths(file).size() == 2);
    tree.write(".editorconfig", std::string(kEditorConfigBytes - 2, '#'));
    TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    // And there may be so many.
    fs::path deep;
    for (std::size_t i = 1; i < kMostEditorConfigs; ++i) {
      deep /= "d";
      tree.write(deep / ".editorconfig", "#");
    }
    tree.write(".editorconfig", "#");
    TEST_CHECK(paths(tree.write(deep / "f.rs", "")).size() == kMostEditorConfigs);
    tree.write(deep / "d/.editorconfig", "#");
    TEST_CHECK(!readEditorConfigs(tree.write(deep / "d/f.rs", ""), CancelToken{}));
    if (::geteuid() != 0) {
      tree.write(".editorconfig", "top");
      TEST_CHECK(::chmod(top.c_str(), 0) == 0);
      TEST_CHECK(!readEditorConfigs(file, CancelToken{}));
    }
  }

  struct Session {
    std::shared_ptr<incant::Engine> engine;
    std::unique_ptr<EngineEditSession> edited;

    Session(const fs::path& file, const std::string& bytes) {
      auto started = incant::Engine::start(*program());
      TEST_CHECK(started.has_value());
      engine = std::move(*started);
      edited = std::make_unique<EngineEditSession>(engine);
      bool open = false;
      edited->open(file.filename().native(), bytes, [&](auto result) { open = result.has_value(); });
      Rig::until([&] { return open; });
      edited->followStyle(file);
      settle();
    }
    void settle() const {
      Rig::until([&] { return !edited->style()->reading() && edited->text().settled(); });
    }
    void edit(incant::Request request) const {
      const_cast<incant::EditedText&>(edited->text()).edit(std::move(request));
    }
    std::string content() const {
      std::optional<std::string> out;
      const_cast<incant::EditedText&>(edited->text()).copy([&](auto bytes) { out = bytes.value_or("none"); });
      Rig::until([&] { return out.has_value(); });
      return *out;
    }
    // What a save writes. `meanwhile` runs right after the save key.
    std::string save(const std::function<void()>& meanwhile = {}) const {
      std::optional<PreviewEditSession::SaveBytes> given;
      edited->requestSave([&](PreviewEditSession::SaveBytes bytes) { given = std::move(bytes); });
      if (meanwhile) {
        meanwhile();
      }
      Rig::until([&] { return given.has_value(); });
      TEST_CHECK(given->bytes.has_value());
      edited->saved(given->revision);
      settle();
      return *given->bytes;
    }
  };

  constexpr const char* kTidies = "[*]\ntrim_trailing_whitespace = true\ninsert_final_newline = true\n";

  void tidiesAsTheySay() {
    const Tree tree;
    tree.write(".editorconfig", kTidies);
    const auto file = tree.write("a.rs", "");
    {
      const Session session(file, "a  \nb");
      TEST_CHECK(session.save() == "a  \nb"); // nothing of the user's to save, so nothing is cleaned
      session.edit(incant::request::insert("x"));
      // What is typed after the save key waits for the next save.
      const auto written = session.save([&] { session.edit(incant::request::insert("y ")); });
      TEST_CHECK(written == "xa\nb\n");
      TEST_CHECK(session.edited->modified());
      TEST_CHECK(session.save() == "xy a\nb\n" && !session.edited->modified());
      session.edit(incant::request::undo());
      session.edit(incant::request::undo()); // the cleaning, in one step
      TEST_CHECK(session.content() == "xa  \nb");
    }
    // Only as far as they say so.
    tree.write(".editorconfig", "[*]\ntrim_trailing_whitespace = true\n");
    {
      const Session session(file, "a \nb");
      session.edit(incant::request::insert("x"));
      TEST_CHECK(session.save() == "xa\nb");
    }
    tree.write(".editorconfig", "[*]\ninsert_final_newline = true\n");
    {
      const Session session(file, "a \nb");
      session.edit(incant::request::insert("x"));
      TEST_CHECK(session.save() == "xa \nb\n");
    }
    tree.write(".editorconfig", "[*.py]\ninsert_final_newline = true\ntrim_trailing_whitespace = true\n");
    {
      const Session session(file, "a \nb");
      session.edit(incant::request::insert("x"));
      TEST_CHECK(session.save() == "xa \nb");
    }
  }

  // A save before they are read waits for them, but not for long.
  void waitsForTheFirstRead() {
    const Tree tree;
    tree.write(".editorconfig", kTidies);
    const auto file = tree.write("a.rs", "");
    for (const bool stuck : {false, true}) {
      std::atomic<bool> done = !stuck;
      auto engine = incant::Engine::start(*program());
      TEST_CHECK(engine.has_value());
      EngineEditSession session(std::move(*engine));
      bool open = false;
      session.open("a.rs", "a  \nb", [&](auto result) { open = result.has_value(); });
      Rig::until([&] { return open; });
      for (int i = 0; stuck && i < 100; ++i) { // so there is no worker for the files
        runJob<int>(
            [&done] {
              done.wait(false);
              return 0;
            },
            [](const auto&) {}
        );
      }
      const_cast<incant::EditedText&>(session.text()).edit(incant::request::insert("x"));
      session.followStyle(file);
      std::vector<std::string> given;
      const auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < 2; ++i) {
        session.requestSave([&](const PreviewEditSession::SaveBytes& save) {
          given.push_back(save.bytes.value_or("none"));
        });
      }
      TEST_CHECK(given.empty() && session.style()->reading());
      Rig::until([&] { return given.size() == 2; });
      TEST_CHECK(session.style()->reading() == stuck);
      TEST_CHECK(given == std::vector<std::string>(2, stuck ? "xa  \nb" : "xa\nb\n"));
      TEST_CHECK(!stuck || std::chrono::steady_clock::now() - start >= EditorStyle::kPatience);
      done = true;
      done.notify_all();
      // It waits that long once only, and what they say counts as soon as it is known.
      Rig::until([&] { return !session.style()->reading(); });
      session.requestSave([&](const PreviewEditSession::SaveBytes& save) {
        given.push_back(save.bytes.value_or("none"));
      });
      Rig::until([&] { return given.size() == 3; });
      TEST_CHECK(given.back() == "xa\nb\n");
      waitForBackgroundJobs();
      Rig::pump();
    }
    // Dropped by the first of two that wait, which the second one does not see.
    {
      auto started = incant::Engine::start(*program());
      TEST_CHECK(started.has_value());
      incant::EditedText text(std::move(*started));
      auto style = std::make_unique<EditorStyle>(text, file);
      int runs = 0;
      const auto drop = [&] {
        ++runs;
        style.reset();
      };
      style->whenKnown(drop);
      style->whenKnown(drop);
      Rig::until([&] { return runs > 0; });
      TEST_CHECK(runs == 1 && style == nullptr);
    }
    // Dropped while a save waits.
    auto engine = incant::Engine::start(*program());
    TEST_CHECK(engine.has_value());
    auto session = std::make_unique<EngineEditSession>(std::move(*engine));
    session->followStyle(file);
    session->requestSave([](const auto&) { TEST_CHECK(false); });
    session.reset();
    waitForBackgroundJobs();
    Rig::pump();
  }

  void indentsAsTheySay() {
    const Tree tree;
    tree.write(".editorconfig", "[*]\nindent_style = space\nindent_size = 3\n");
    const Session session(tree.write("a.rs", ""), "\tx\n\ty\nz\n");
    session.edit(incant::request::lines(incant::LineAction::Indent));
    TEST_CHECK(session.save() == "   \tx\n\ty\nz\n");
  }

  // Told once each time it is another one, and not at all while they say nothing of it.
  void tellsTheWidthOfTabs() {
    const Tree tree;
    const auto file = tree.write("a.rs", "");
    const Session session(file, "\tx\n");
    const auto width = [&] { return session.edited->style()->tabWidth(); };
    TEST_CHECK(width() == 0);
    const auto save = [&](const char* config) {
      tree.write(".editorconfig", config);
      session.edit(incant::request::insert("x"));
      (void)session.save();
      return width();
    };
    TEST_CHECK(save("[*]\nindent_style = tab\ntab_width = 8\n") == 8);
    TEST_CHECK(save("[*]\nindent_style = tab\nindent_size = 2\n") == 2); // as wide as a step
    TEST_CHECK(save("[*.py]\ntab_width = 8\n") == 0);
    TEST_CHECK(save("[*]\ntab_width = 3\n") == 3);
    fs::remove(tree.root / ".editorconfig");
    fs::create_directory(tree.root / ".editorconfig"); // cannot be read
    session.edit(incant::request::insert("x"));
    (void)session.save();
    TEST_CHECK(width() == 0);
  }

  // They are read again with every save, and while one cannot be read the text is saved as it is.
  void followsTheFiles() {
    const Tree tree;
    const auto file = tree.write("a.rs", "");
    const Session session(file, "a \n");
    session.edit(incant::request::insert("x"));
    TEST_CHECK(session.save() == "xa \n");
    tree.write(".editorconfig", kTidies);
    session.edit(incant::request::insert("x"));
    TEST_CHECK(session.save() == "xxa \n"); // as they were when it was saved last
    session.edit(incant::request::insert("x"));
    TEST_CHECK(session.save() == "xxxa\n");
    fs::remove(tree.root / ".editorconfig");
    fs::create_directory(tree.root / ".editorconfig");
    session.edit(incant::request::insert(" \n"));
    TEST_CHECK(session.save() == "xxx\na\n");
    session.edit(incant::request::insert(" \n"));
    TEST_CHECK(session.save() == "xxx\n \na\n");
  }

  // When the engine refuses them, what the ones before said no longer holds.
  void countsNoneWhenTheEngineRefuses() {
    const Tree tree;
    tree.write(".editorconfig", kTidies);
    const Session session(tree.write("a.rs", ""), "a \n");
    session.edit(incant::request::insert("x"));
    // Luciole reads it, but it gets too large with what stands for bytes that are no text.
    tree.write(".editorconfig", std::string(kTidies) + "#" + std::string(kEditorConfigBytes / 2, '\xE9') + "\n");
    TEST_CHECK(session.save() == "xa\n"); // as they were when it was opened
    session.edit(incant::request::insert(" \n"));
    TEST_CHECK(session.save() == "x \na\n");
  }

  // Only the last read counts, however late what came of the one before is there.
  void forgetsWhatWasReadBefore() {
    for (const bool asked : {false, true}) {
      const Tree tree;
      const Session session(tree.write("a.rs", ""), "a \n");
      const auto revision = session.edited->revision();
      std::atomic<bool> done = false;
      const auto pumpFor = [](std::chrono::milliseconds time) {
        for (const auto start = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - start < time;) {
          Rig::pump();
        }
      };
      if (asked) {
        TEST_CHECK(::kill(session.engine->pid(), SIGSTOP) == 0); // so that its answer is late
      }
      tree.write(".editorconfig", kTidies);
      session.edited->saved(revision);
      waitForBackgroundJobs();
      if (asked) {
        pumpFor(std::chrono::milliseconds(100));
      }
      for (int i = 0; i < 100; ++i) { // and no worker is there for the next one
        runJob<int>(
            [&done] {
              done.wait(false);
              return 0;
            },
            [](const auto&) {}
        );
      }
      fs::remove(tree.root / ".editorconfig");
      session.edited->saved(revision);
      if (asked) {
        TEST_CHECK(::kill(session.engine->pid(), SIGCONT) == 0);
      }
      pumpFor(std::chrono::milliseconds(300));
      TEST_CHECK(session.edited->style()->reading());
      done = true;
      done.notify_all();
      session.settle();
      session.edit(incant::request::insert("x"));
      TEST_CHECK(session.save() == "xa \n");
      waitForBackgroundJobs();
      Rig::pump();
    }
  }

  // Dropped while they are read, or while the engine is asked.
  void endsAtAnyTime() {
    const Tree tree;
    tree.write(".editorconfig", kTidies);
    const auto file = tree.write("a.rs", "");
    for (const bool waits : {false, true}) {
      auto engine = incant::Engine::start(*program());
      TEST_CHECK(engine.has_value());
      auto session = std::make_unique<EngineEditSession>(*engine);
      bool open = false;
      session->open("a.rs", "a \n", [&](auto result) { open = result.has_value(); });
      Rig::until([&] { return open; });
      session->followStyle(file);
      if (waits) {
        waitForBackgroundJobs();
        Rig::pump();
      }
      session.reset();
      waitForBackgroundJobs();
      Rig::pump();
    }
  }
} // namespace

int main() {
  readsUpToTheRoot();
  countsNoneWhenOneCannotBeRead();
  if (!incant::findEngine(incant::EnginePlaces::fromProcess())) {
    std::println("skipped, as there is no text engine");
    return 77;
  }
  tidiesAsTheySay();
  waitsForTheFirstRead();
  indentsAsTheySay();
  tellsTheWidthOfTabs();
  followsTheFiles();
  countsNoneWhenTheEngineRefuses();
  forgetsWhatWasReadBefore();
  endsAtAnyTime();
  return 0;
}
