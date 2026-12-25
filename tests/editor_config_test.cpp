#include "app/page/editor_config.h"
#include "app/page/preview_edit_engine.h"
#include "engine_editor_rig.h"
#include "fs/background_job.h"
#include "temp_folder.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <sys/stat.h>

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

  void indentsAsTheySay() {
    const Tree tree;
    tree.write(".editorconfig", "[*]\nindent_style = space\nindent_size = 3\n");
    const Session session(tree.write("a.rs", ""), "\tx\n\ty\nz\n");
    session.edit(incant::request::lines(incant::LineAction::Indent));
    TEST_CHECK(session.save() == "   \tx\n\ty\nz\n");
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
  indentsAsTheySay();
  followsTheFiles();
  endsAtAnyTime();
  return 0;
}
