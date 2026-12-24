#include "git/git_program.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <glib.h>
#include <memory>
#include <optional>
#include <poll.h>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace luciole::git {
  namespace {
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds kCancelCheck{50};
    constexpr std::chrono::milliseconds kExitCheck{1};
    constexpr std::size_t kReadStep = std::size_t{64} * 1024;
    constexpr std::size_t kComplaintLimit = 2000;

    // Settings of a repository that could start a program or reach another machine, set back. Those of git's commands
    // here that could run a filter or a text converter are not used, or are told not to.
    constexpr std::array kCarefully{
        "--no-pager",
        "--no-optional-locks",
        "--literal-pathspecs",
        "-c",
        "core.fsmonitor=false",
        "-c",
        "core.hooksPath=/dev/null",
        "-c",
        "protocol.allow=never",
    };

    struct Fd {
      int value = -1;
      Fd() = default;
      ~Fd() { reset(); }
      Fd(const Fd&) = delete;
      Fd& operator=(const Fd&) = delete;
      void reset() {
        if (value >= 0) {
          ::close(std::exchange(value, -1));
        }
      }
    };

    // Which GIT_* variables a program keeps: those that say how git itself is set up. The others name a repository, an
    // index or programs to run, and may be left from a shell or a hook this process was started in.
    bool keeps(std::string_view name) {
      constexpr std::array kKept{
          std::string_view{"GIT_CEILING_DIRECTORIES"}, std::string_view{"GIT_CONFIG_COUNT"},
          std::string_view{"GIT_CONFIG_GLOBAL"},       std::string_view{"GIT_CONFIG_NOSYSTEM"},
          std::string_view{"GIT_CONFIG_SYSTEM"},       std::string_view{"GIT_DISCOVERY_ACROSS_FILESYSTEM"},
          std::string_view{"GIT_EXEC_PATH"},
      };
      if (name == "SSH_ASKPASS") {
        return false;
      }
      return !name.starts_with("GIT_")
          || std::ranges::contains(kKept, name)
          || name.starts_with("GIT_CONFIG_KEY_")
          || name.starts_with("GIT_CONFIG_VALUE_");
    }

    std::vector<std::string> environment() {
      std::vector<std::string> out;
      const std::unique_ptr<gchar*, decltype(&g_strfreev)> all(g_get_environ(), &g_strfreev);
      for (auto* entry = all.get(); *entry != nullptr; ++entry) {
        const std::string_view text(*entry);
        if (keeps(text.substr(0, text.find('='))) && !text.starts_with("LC_ALL=")) {
          out.emplace_back(text);
        }
      }
      // A partial clone does not fetch what it lacks, over no transport, also where a git does not know the first
      // setting; nobody is asked for a password, and what git says is English.
      for (const auto* set :
           {"GIT_NO_LAZY_FETCH=1", "GIT_ALLOW_PROTOCOL=", "GIT_TERMINAL_PROMPT=0", "GIT_OPTIONAL_LOCKS=0",
            "LC_ALL=C"}) {
        out.emplace_back(set);
      }
      return out;
    }

    std::vector<gchar*> pointers(std::vector<std::string>& strings) {
      std::vector<gchar*> out;
      out.reserve(strings.size() + 1);
      for (auto& string : strings) {
        out.push_back(string.data());
      }
      out.push_back(nullptr);
      return out;
    }

    // The process, killed and collected when nobody waited for it.
    struct Child {
      GPid pid = 0;
      Child() = default;
      ~Child() {
        if (pid != 0) {
          (void)::kill(pid, SIGKILL);
          int status = 0;
          while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
          }
        }
      }
      Child(const Child&) = delete;
      Child& operator=(const Child&) = delete;
    };

    std::optional<RunProblem> stopNow(const CancelToken& token, Clock::time_point deadline) {
      if (token.cancelled()) {
        return RunProblem::Cancelled;
      }
      return Clock::now() >= deadline ? std::optional(RunProblem::TooLong) : std::nullopt;
    }

    // Reads what is there; false at the end of the stream or when it cannot be read.
    bool take(int fd, std::string& into) {
      std::array<char, kReadStep> buffer{};
      const auto got = ::read(fd, buffer.data(), buffer.size());
      if (got > 0) {
        into.append(buffer.data(), static_cast<std::size_t>(got));
        return true;
      }
      return got < 0 && (errno == EINTR || errno == EAGAIN);
    }

    std::expected<int, RunFailure> exitStatus(Child& child, const CancelToken& token, Clock::time_point deadline) {
      // Its output has ended, so it is about to.
      while (true) {
        int status = 0;
        const auto ended = ::waitpid(child.pid, &status, WNOHANG);
        if (ended == child.pid) {
          child.pid = 0;
          if (!WIFEXITED(status)) {
            return std::unexpected(RunFailure{.problem = RunProblem::Broken, .detail = "git was ended by a signal"});
          }
          return WEXITSTATUS(status);
        }
        if (ended < 0 && errno != EINTR) {
          child.pid = 0;
          return std::unexpected(RunFailure{.problem = RunProblem::Broken, .detail = std::strerror(errno)});
        }
        if (const auto problem = stopNow(token, deadline)) {
          return std::unexpected(RunFailure{.problem = *problem, .detail = "git did not end"});
        }
        std::this_thread::sleep_for(kExitCheck);
      }
    }
  } // namespace

  std::expected<Output, RunFailure>
  run(const std::filesystem::path& folder, const std::vector<std::string>& arguments, const Limits& limits,
      const CancelToken& token) {
    std::vector<std::string> words{"git"};
    words.insert(words.end(), kCarefully.begin(), kCarefully.end());
    words.insert(words.end(), {"-C", folder.string()});
    words.insert(words.end(), arguments.begin(), arguments.end());
    auto settings = environment();
    auto argv = pointers(words);
    auto envp = pointers(settings);

    const auto deadline = Clock::now() + limits.time;
    Child child;
    Fd output;
    Fd complaints;
    GError* error = nullptr;
    // Without a flag for it, its standard input is empty.
    const auto flags =
        static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_CLOEXEC_PIPES);
    if (g_spawn_async_with_pipes(
            "/", argv.data(), envp.data(), flags, nullptr, nullptr, &child.pid, nullptr, &output.value,
            &complaints.value, &error
        )
        == FALSE) {
      const std::unique_ptr<GError, decltype(&g_error_free)> owned(error, &g_error_free);
      child.pid = 0;
      return std::unexpected(RunFailure{.problem = RunProblem::NotStarted, .detail = owned->message});
    }

    Output out;
    while (output.value >= 0 || complaints.value >= 0) {
      if (const auto problem = stopNow(token, deadline)) {
        return std::unexpected(RunFailure{.problem = *problem, .detail = std::move(out.complaint)});
      }
      std::array<pollfd, 2> ends{
          pollfd{.fd = output.value, .events = POLLIN, .revents = 0},
          pollfd{.fd = complaints.value, .events = POLLIN, .revents = 0},
      };
      const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
      const auto wait = std::clamp(left, std::chrono::milliseconds(1), kCancelCheck);
      if (::poll(ends.data(), ends.size(), static_cast<int>(wait.count())) < 0 && errno != EINTR) {
        return std::unexpected(RunFailure{.problem = RunProblem::Broken, .detail = std::strerror(errno)});
      }
      if (ends[0].revents != 0 && !take(output.value, out.bytes)) {
        output.reset();
      }
      if (out.bytes.size() > limits.output) {
        return std::unexpected(RunFailure{.problem = RunProblem::TooMuch, .detail = {}});
      }
      if (ends[1].revents != 0 && !take(complaints.value, out.complaint)) {
        complaints.reset();
      }
      out.complaint.resize(std::min(out.complaint.size(), kComplaintLimit));
    }
    auto status = exitStatus(child, token, deadline);
    if (!status) {
      return std::unexpected(std::move(status.error()));
    }
    out.status = *status;
    return out;
  }
} // namespace luciole::git
