#include "app/page/formatter_program.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <print>
#include <source_location>
#include <string>
#include <sys/stat.h>
#include <thread>

// The user's formatters: how they are found and started, what they are given, which answers count, and that nothing of
// one is left.
namespace {
  namespace fs = std::filesystem;
  using namespace luciole;
  using namespace std::chrono_literals;

  struct Folder {
    luciole::test::TempFolder temp{"luciole-formatter"};
    fs::path project = temp.path() / "project";
    fs::path file = project / "a file; $(touch hit).txt";
    Folder() {
      fs::create_directories(project);
      std::ofstream(file) << "on disk";
    }
    std::string read(const fs::path& name) const {
      std::ifstream input(temp.path() / name, std::ios::binary);
      return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
    fs::path script(const fs::path& name, const std::string& body) const {
      fs::create_directories((temp.path() / name).parent_path());
      std::ofstream(temp.path() / name) << "#!/bin/sh\n" << body << "\n";
      TEST_CHECK(::chmod((temp.path() / name).c_str(), 0700) == 0);
      return temp.path() / name;
    }
  };

  constexpr FormatterLimits kLimits{.output = 1'000'000, .time = 20s};

  std::expected<std::string, std::string>
  run(const Folder& folder, const std::string& shell, std::string_view text = "text\n",
      const FormatterLimits& limits = kLimits, const CancelToken& token = {}) {
    return runFormatter({"sh", "-c", shell, "sh", "{file}"}, folder.file, text, limits, token);
  }

  void refuses(
      const std::expected<std::string, std::string>& got, std::string_view part,
      std::source_location caller = std::source_location::current()
  ) {
    if (got || !got.error().contains(part)) {
      std::println("line {}: {}", caller.line(), got ? "an answer: " + *got : got.error());
      TEST_CHECK(false);
    }
  }

  bool gone(int pid) {
    for (int i = 0; i < 2000; ++i) {
      if (::kill(pid, 0) != 0 && errno == ESRCH) {
        return true;
      }
      std::this_thread::sleep_for(1ms);
    }
    return false;
  }

  void givesTheText() {
    const Folder folder;
    TEST_CHECK(run(folder, "tr a-z A-Z") == "TEXT\n");
    // Its arguments are its own, whatever is in them, and it works in the file's folder.
    TEST_CHECK(run(folder, "cat >/dev/null; printf '%s' \"$1\"") == folder.file.native());
    TEST_CHECK(run(folder, "cat >/dev/null; pwd -P") == fs::canonical(folder.project).native() + "\n");
    TEST_CHECK(
        runFormatter({"echo", "a;b $(c) {file}{file}"}, folder.file, "", kLimits, {})
        == "a;b $(c) " + folder.file.native() + folder.file.native() + "\n"
    );
    TEST_CHECK(!fs::exists(folder.project / "hit"));
    // Much more than a pipe holds, both ways at once and after all was read.
    std::string much;
    while (much.size() < 900'000) {
      much += "a line of some length, of which there are many\n";
    }
    TEST_CHECK(run(folder, "cat", much) == much);
    TEST_CHECK(run(folder, "t=$(cat; echo .); printf '%s' \"${t%.}\"", much) == much);
    // It need not read what it does not want.
    TEST_CHECK(run(folder, "exec <&-; sleep 0.1; echo done", much) == "done\n");
    TEST_CHECK(run(folder, "echo loud >&2; cat") == "text\n");
    // Nothing gives nothing.
    TEST_CHECK(run(folder, "cat", "") == "");
    g_setenv("XDG_ACTIVATION_TOKEN", "token", TRUE);
    TEST_CHECK(run(folder, "cat >/dev/null; echo \"[$XDG_ACTIVATION_TOKEN]\"") == "[]\n");
    g_unsetenv("XDG_ACTIVATION_TOKEN");
  }

  void refusesBadAnswers() {
    const Folder folder;
    refuses(run(folder, "cat; exit 3"), "ended with 3");
    refuses(run(folder, "cat; echo; echo 'line 3: \033[31mwrong' >&2; echo more >&2; exit 1"), "line 3: ");
    TEST_CHECK(!run(folder, "echo one >&2; echo two >&2; exit 1").error().contains("two"));
    refuses(run(folder, "cat; kill -9 $$"), "signal");
    refuses(run(folder, "cat >/dev/null"), "empty");
    refuses(run(folder, "cat >/dev/null; printf 'a\\377b'"), "UTF-8");
    refuses(run(folder, "cat >/dev/null; printf 'a\\000b'"), "UTF-8");
    refuses(run(folder, "yes", "text", {.output = 100'000, .time = 20s}), "more than");
    TEST_CHECK(run(folder, "head -c 1000 /dev/zero | tr '\\0' a", "x", {.output = 1000, .time = 20s})->size() == 1000);
    refuses(run(folder, "head -c 1001 /dev/zero | tr '\\0' a", "x", {.output = 1000, .time = 20s}), "more than");
  }

  void findsPrograms() {
    const Folder folder;
    const auto ours = folder.script("bin/ours", "echo ours");
    folder.script("project/theirs", "echo theirs");
    const std::string path = g_getenv("PATH");
    const auto formats = [&](const std::string& program) {
      return runFormatter({program}, folder.file, "x", kLimits, {});
    };
    TEST_CHECK(formats(ours.native()) == "ours\n");
    refuses(formats("ours"), "not in PATH");
    g_setenv("PATH", ("/nowhere:" + ours.parent_path().native() + ":" + path).c_str(), TRUE);
    TEST_CHECK(formats("ours") == "ours\n");
    // Nothing of the project's is found, also when PATH has a folder that would be looked for in it.
    const auto before = fs::current_path();
    fs::current_path(folder.project);
    for (const char* relative : {"", ".", ":", "./", "../project"}) {
      g_setenv("PATH", (std::string(relative) + ":" + path + ":" + relative).c_str(), TRUE);
      refuses(formats("theirs"), "not in PATH");
    }
    fs::current_path(before);
    g_setenv("PATH", path.c_str(), TRUE);
    refuses(formats("/nowhere/at/all"), "did not start");
  }

  // The time limit and a cancelled run end the program and all it started.
  void leavesNothing() {
    const Folder folder;
    const auto pids = folder.temp.path() / "pids";
    const std::string starts = "sleep 100 & echo $! $$ > '" + pids.native() + "'; ";
    const auto ended = [&] {
      int child = 0;
      int shell = 0;
      std::ifstream(pids) >> child >> shell;
      fs::remove(pids);
      TEST_CHECK(child > 0 && shell > 0);
      return gone(child) && gone(shell);
    };
    const auto start = std::chrono::steady_clock::now();
    refuses(run(folder, starts + "wait", "x", {.output = 100, .time = 300ms}), "longer than");
    TEST_CHECK(ended());
    refuses(run(folder, starts + "yes", "x", {.output = 100, .time = 20s}), "more than");
    TEST_CHECK(ended());
    // One that ends well may leave something behind, which holds its output open.
    TEST_CHECK(run(folder, starts + "echo out") == "out\n");
    TEST_CHECK(ended());
    CancelToken token;
    std::thread other([&] {
      while (folder.read("pids").empty()) {
        std::this_thread::sleep_for(1ms);
      }
      token.cancel();
    });
    TEST_CHECK(!run(folder, starts + "wait", "x", kLimits, token));
    other.join();
    TEST_CHECK(ended());
    TEST_CHECK(std::chrono::steady_clock::now() - start < 15s);
  }
} // namespace

int main() {
  givesTheText();
  refusesBadAnswers();
  findsPrograms();
  leavesNothing();
  return 0;
}
