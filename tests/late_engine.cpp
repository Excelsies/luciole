// Stands between a test and the text engine, and hands on every answer in its order, but late. LATE_ENGINE_REAL is the
// engine, and LATE_ENGINE_TIMES a file with the shortest and the longest delay in milliseconds and a seed for those in
// between, read again whenever it has changed.

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <poll.h>
#include <random>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace {
  using Clock = std::chrono::steady_clock;

  struct Answer {
    Clock::time_point due;
    std::string bytes;
  };

  // A whole frame from the start of the bytes, or nothing.
  std::string takeFrame(std::string& bytes) {
    std::uint32_t size = 0;
    if (bytes.size() < sizeof(size)) {
      return {};
    }
    std::memcpy(&size, bytes.data(), sizeof(size));
    if (bytes.size() < sizeof(size) + size) {
      return {};
    }
    auto frame = bytes.substr(0, sizeof(size) + size);
    bytes.erase(0, frame.size());
    return frame;
  }

  void writeAll(int to, const std::string& bytes) {
    for (std::size_t at = 0; at < bytes.size();) {
      const auto written = ::write(to, bytes.data() + at, bytes.size() - at);
      if (written < 0 && errno != EINTR) {
        std::_Exit(0); // nobody hears it any more
      }
      at += static_cast<std::size_t>(std::max<ssize_t>(written, 0));
    }
  }

  struct Delays {
    std::string settings;
    std::mt19937 random;
    std::uniform_int_distribution<int> each{0, 0};

    Clock::duration next() {
      std::ifstream file(std::getenv("LATE_ENGINE_TIMES"));
      std::string now;
      std::getline(file, now);
      if (now != settings && std::count(now.begin(), now.end(), ' ') == 2) {
        settings = now;
        char* at = now.data();
        const auto least = std::strtol(at, &at, 10);
        const auto most = std::strtol(at, &at, 10);
        random.seed(static_cast<std::uint32_t>(std::strtoul(at, &at, 10)));
        each = std::uniform_int_distribution(static_cast<int>(least), static_cast<int>(most));
      }
      return std::chrono::milliseconds(each(random));
    }
  };
} // namespace

int main() {
  std::array<int, 2> in{};
  std::array<int, 2> out{};
  if (::pipe(in.data()) != 0 || ::pipe(out.data()) != 0) {
    return 1;
  }
  const auto engine = ::fork();
  if (engine == 0) {
    ::dup2(in[0], STDIN_FILENO);
    ::dup2(out[1], STDOUT_FILENO);
    for (const int end : {in[0], in[1], out[0], out[1]}) {
      ::close(end);
    }
    const char* const program = std::getenv("LATE_ENGINE_REAL");
    ::execl(program, program, nullptr);
    std::_Exit(127);
  }
  ::close(in[0]);
  ::close(out[1]);
  (void)std::signal(SIGPIPE, SIG_IGN);

  Delays delays;
  std::string answers;
  std::deque<Answer> late;
  Clock::time_point last{};
  std::array<char, 65536> bytes{};
  for (bool asks = true; true;) {
    while (!late.empty() && late.front().due <= Clock::now()) {
      writeAll(STDOUT_FILENO, late.front().bytes);
      late.pop_front();
    }
    int patience = -1;
    if (!late.empty()) {
      const auto left = std::chrono::ceil<std::chrono::milliseconds>(late.front().due - Clock::now()).count();
      patience = static_cast<int>(std::max<std::int64_t>(left, 0));
    }
    std::array<pollfd, 2> ends{
        {{.fd = asks ? STDIN_FILENO : -1, .events = POLLIN, .revents = 0},
         {.fd = out[0], .events = POLLIN, .revents = 0}}
    };
    if (::poll(ends.data(), ends.size(), patience) < 0 && errno != EINTR) {
      return 1;
    }
    if (ends[0].revents != 0) {
      const auto got = ::read(STDIN_FILENO, bytes.data(), bytes.size());
      if (got <= 0) {
        asks = false;
        ::close(in[1]); // which ends the engine
      } else {
        writeAll(in[1], std::string(bytes.data(), static_cast<std::size_t>(got)));
      }
    }
    if (ends[1].revents != 0) {
      const auto got = ::read(out[0], bytes.data(), bytes.size());
      if (got <= 0) {
        ::waitpid(engine, nullptr, 0);
        return 0;
      }
      answers.append(bytes.data(), static_cast<std::size_t>(got));
      for (auto frame = takeFrame(answers); !frame.empty(); frame = takeFrame(answers)) {
        last = std::max(last, Clock::now() + delays.next());
        late.push_back({.due = last, .bytes = std::move(frame)});
      }
    }
  }
}
