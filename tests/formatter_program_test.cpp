#include "app/page/formatter_check.h"
#include "app/page/formatter_program.h"
#include "temp_folder.h"
#include "test_check.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <glib.h>
#include <iterator>
#include <print>
#include <source_location>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
  int slowReads = 0; // so many milliseconds each read takes
} // namespace

extern "C" ssize_t read(int fd, void* into, size_t size) {
  static const auto real = reinterpret_cast<ssize_t (*)(int, void*, size_t)>(::dlsym(RTLD_NEXT, "read"));
  if (slowReads > 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(slowReads));
  }
  return real(fd, into, size);
}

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
    g_setenv("DESKTOP_STARTUP_ID", "id", TRUE);
    TEST_CHECK(run(folder, "cat >/dev/null; echo \"[$DESKTOP_STARTUP_ID]\"") == "[]\n");
    g_unsetenv("DESKTOP_STARTUP_ID");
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
    // A folder of that name and a file that is no program do not hide it.
    fs::create_directories(folder.temp.path() / "folder/ours");
    folder.script("plain/ours", "echo plain");
    TEST_CHECK(::chmod((folder.temp.path() / "plain/ours").c_str(), 0600) == 0);
    for (const char* first : {"folder", "plain"}) {
      const auto before = (folder.temp.path() / first).native() + ":";
      g_setenv("PATH", std::format("{}{}:{}", before, ours.parent_path().native(), path).c_str(), TRUE);
      TEST_CHECK(formats("ours") == "ours\n");
      g_setenv("PATH", (before + path).c_str(), TRUE);
      refuses(formats("ours"), "not in PATH");
    }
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

  std::string words(int first, int count) {
    std::string out;
    for (int i = first; i < first + count; ++i) {
      out += std::format("Word{} ", i);
    }
    return out;
  }

  void knowsAnotherText() {
    // One word in ten is enough, and fewer than 20 are none to judge by.
    TEST_CHECK(nearlyAllGone(words(0, 20), words(19, 1)) && !nearlyAllGone(words(0, 20), words(18, 2)));
    TEST_CHECK(nearlyAllGone(words(0, 21), words(19, 2)) && !nearlyAllGone(words(0, 21), words(18, 3)));
    TEST_CHECK(nearlyAllGone(words(0, 20), "All done!") && !nearlyAllGone(words(0, 19), "All done!"));
    TEST_CHECK(nearlyAllGone(words(0, 20), "") && nearlyAllGone(words(0, 20), "word1 word1 word1"));
    // Words of the text many times over are not many words.
    TEST_CHECK(!nearlyAllGone(words(0, 5) + words(0, 5) + words(0, 5) + words(0, 5) + words(0, 5), "done"));
    // Blanks, case, quotes and order are the formatter's.
    TEST_CHECK(!nearlyAllGone(
        "SELECT a1,b2,c3,d4,e5,f6,g7,h8,i9,j10,k11,l12,m13,n14,o15,p16,q17,r18,s19,t20",
        "select\n  \"A1\",\n  \"B2\"\n  \"C3\""
    ));
    // A language without blanks, also when its letters are written as numbers.
    const std::string many = "一丁七万丈三上下不与丐丑专且世丘丙业丛东丝丢两严";
    TEST_CHECK(
        nearlyAllGone(many, "done") && !nearlyAllGone(many, "丝丢两") && !nearlyAllGone(many, "\\u4e1d\\u4e22\\u4E24")
    );
    TEST_CHECK(nearlyAllGone(many, "\\u4e1") && nearlyAllGone(many, "\\u00zz \\"));
    // Only its start and so many words are looked for, also when that ends within a character.
    TEST_CHECK(!nearlyAllGone(std::string((1024 * 1024) - 1, ' ') + many, "done"));
    TEST_CHECK(nearlyAllGone(words(0, 100'000), words(50'000, 50'000)));
    // A large one takes no time worth to speak of.
    std::string large = words(0, 100);
    while (large.size() < 4'000'000) {
      large += "a line of some length, of which there are many\n";
    }
    const auto start = std::chrono::steady_clock::now();
    TEST_CHECK(nearlyAllGone(words(0, 100), large.substr(1000)));
    std::println("{}", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start));
    TEST_CHECK(std::chrono::steady_clock::now() - start < 20s);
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

  std::string leftInThePipe() { return std::string(std::size_t{900} * 1024, 'x') + "end"; }

  // This program as a formatter that has ended long before all it wrote is read.
  int writesAndEnds() {
    const auto text = leftInThePipe();
    const bool fits = ::fcntl(STDOUT_FILENO, F_SETPIPE_SZ, 1024 * 1024) >= 0;
    return fits && ::write(STDOUT_FILENO, text.data(), text.size()) == std::ssize(text) ? 0 : 1;
  }

  void readsWhatIsLeft() {
    const Folder folder;
    const auto self = fs::read_symlink("/proc/self/exe").native();
    const FormatterLimits limits{.output = 1024 * 1024, .time = 20s};
    for (int i = 0; i < 20; ++i) {
      TEST_CHECK(runFormatter({self, "--writes-and-ends"}, folder.file, "", limits, {}) == leftInThePipe());
    }
    // Reading that takes longer than the time for what others hold open, and goes on past the program's time.
    slowReads = 350;
    const auto start = std::chrono::steady_clock::now();
    const auto slow =
        runFormatter({self, "--writes-and-ends"}, folder.file, "", {.output = limits.output, .time = 3s}, {});
    slowReads = 0;
    TEST_CHECK(slow == leftInThePipe() && std::chrono::steady_clock::now() - start > 3s);
  }

  // What left the program's group is not ended with it. It holds the output open, which the text does not wait for.
  void waitsForNobodyElse() {
    const Folder folder;
    const auto pid = folder.temp.path() / "pid";
    // It runs on, but for one that wrote where nobody reads any more.
    const auto stops = [&](bool writes = false) {
      int left = 0;
      std::ifstream(pid) >> left;
      fs::remove(pid);
      TEST_CHECK(left > 0 && (writes || ::kill(left, 0) == 0));
      (void)::kill(left, SIGKILL);
    };
    const std::string leaves = "setsid sh -c 'echo $$ > "
        + pid.native()
        + "; BODY' & "
          "while [ ! -s "
        + pid.native()
        + " ]; do sleep 0.01; done";
    const auto script = [&](const std::string& body) {
      auto out = leaves;
      return out.replace(out.find("BODY"), 4, body);
    };
    std::string much;
    while (much.size() < 900'000) {
      much += "a line of some length, of which there are many\n";
    }
    const auto start = std::chrono::steady_clock::now();
    TEST_CHECK(run(folder, script("exec sleep 100") + "; cat", much) == much);
    stops();
    refuses(run(folder, script("exec sleep 100") + "; cat; echo wrong >&2; exit 2"), "wrong");
    stops();
    // It writes on and on, a little or as much as it can.
    const auto little = run(folder, script("while :; do echo x; echo y >&2; sleep 0.01; done") + "; cat");
    TEST_CHECK(little && little->contains("text\n"));
    stops(true);
    refuses(run(folder, script("exec yes") + "; cat"), "more than");
    stops(true);
    TEST_CHECK(run(folder, script("exec yes >&2") + "; cat") == "text\n");
    stops(true);
    TEST_CHECK(std::chrono::steady_clock::now() - start < 15s);
    // The time is the program's: what it wrote before its end counts, also when its end comes with the limit's.
    TEST_CHECK(run(folder, script("exec sleep 100") + "; cat; sleep 0.9", "x", {.output = 100, .time = 1500ms}) == "x");
    stops();
  }

  // Luciole is killed while a program runs, which has no one left to end it.
  void endsWithLuciole() {
    const Folder folder;
    const auto pid = folder.temp.path() / "pid";
    const auto luciole = ::fork();
    TEST_CHECK(luciole >= 0);
    if (luciole == 0) {
      (void)run(folder, "echo $$ > '" + pid.native() + "'; exec sleep 100");
      ::_exit(0);
    }
    int program = 0;
    for (int i = 0; i < 5000 && program == 0; ++i) {
      std::ifstream(pid) >> program;
      std::this_thread::sleep_for(1ms);
    }
    TEST_CHECK(program > 0 && ::kill(program, 0) == 0);
    TEST_CHECK(::kill(luciole, SIGKILL) == 0 && ::waitpid(luciole, nullptr, 0) == luciole);
    TEST_CHECK(gone(program));
  }
} // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string_view(argv[1]) == "--writes-and-ends") {
    return writesAndEnds();
  }
  givesTheText();
  refusesBadAnswers();
  findsPrograms();
  knowsAnotherText();
  leavesNothing();
  readsWhatIsLeft();
  waitsForNobodyElse();
  endsWithLuciole();
  return 0;
}
