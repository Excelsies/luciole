#include "git/committed_file.h"

#include "git/git_program.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <glib.h>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>

namespace luciole::git {
  namespace {
    using namespace std::chrono_literals;
    constexpr Limits kEntryLimits{.output = std::size_t{64} * 1024, .time = 3s};
    constexpr Limits kRenameLimits{.output = std::size_t{1024} * 1024, .time = 2s};
    constexpr auto kReadTime = 10s;
    // Larger files of the same size as the committed one are not read to find out that nothing changed.
    constexpr std::uint64_t kHashLimit = std::uint64_t{4} * 1024 * 1024;

    // Git's own mark for a folder of its files: a folder with a history, or a file that names one, as a further
    // worktree and a submodule have.
    bool marksRepository(const std::filesystem::path& mark) {
      std::error_code error;
      const auto status = std::filesystem::status(mark, error);
      if (std::filesystem::is_directory(status)) {
        return std::filesystem::exists(mark / "HEAD", error) && std::filesystem::exists(mark / "objects", error);
      }
      if (!std::filesystem::is_regular_file(status)) {
        return false;
      }
      std::array<char, 8> start{};
      std::ifstream in(mark, std::ios::binary);
      in.read(start.data(), start.size());
      return std::string_view(start.data(), static_cast<std::size_t>(in.gcount())) == "gitdir: ";
    }

    // The digest git names bytes by, with as many digits as `like` has; empty when the file is not what it was.
    std::string objectName(const std::filesystem::path& file, std::uint64_t size, std::size_t digits) {
      const auto kind = digits == 64 ? G_CHECKSUM_SHA256 : G_CHECKSUM_SHA1;
      const std::unique_ptr<GChecksum, decltype(&g_checksum_free)> sum(g_checksum_new(kind), &g_checksum_free);
      const auto feed = [&](std::string_view bytes) {
        g_checksum_update(sum.get(), reinterpret_cast<const guchar*>(bytes.data()), static_cast<gssize>(bytes.size()));
      };
      auto head = "blob " + std::to_string(size);
      head += '\0';
      feed(head);
      std::ifstream in(file, std::ios::binary);
      std::vector<char> buffer(std::size_t{64} * 1024);
      std::uint64_t read = 0;
      while (in && read <= size) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = static_cast<std::size_t>(in.gcount());
        feed({buffer.data(), got});
        read += got;
      }
      return in.eof() && read == size ? g_checksum_get_string(sum.get()) : std::string{};
    }

    // An entry of a commit's tree as ls-tree writes it: mode, kind, object and size, then a tab and the path.
    struct Entry {
      std::string kind;
      std::string mode;
      std::string object;
      std::optional<std::uint64_t> size;
    };
    std::optional<Entry> entryOf(std::string_view text, std::string_view path) {
      const auto end = text.find('\0');
      const auto tab = text.find('\t');
      if (end == std::string_view::npos || tab > end || text.substr(tab + 1, end - tab - 1) != path) {
        return std::nullopt;
      }
      std::vector<std::string_view> words;
      auto facts = text.substr(0, tab);
      while (!facts.empty()) {
        const auto start = facts.find_first_not_of(' ');
        if (start == std::string_view::npos) {
          break;
        }
        const auto stop = std::min(facts.find(' ', start), facts.size());
        words.push_back(facts.substr(start, stop - start));
        facts.remove_prefix(stop);
      }
      if (words.size() != 4) {
        return std::nullopt;
      }
      Entry out{
          .kind = std::string(words[1]), .mode = std::string(words[0]), .object = std::string(words[2]), .size = {}
      };
      std::uint64_t size = 0;
      const auto* last = words[3].data() + words[3].size();
      if (const auto read = std::from_chars(words[3].data(), last, size); read.ec == std::errc{} && read.ptr == last) {
        out.size = size;
      }
      return out;
    }

    bool hasNoCommit(const std::filesystem::path& folder, const CancelToken& token) {
      const auto head = run(folder, {"rev-parse", "--quiet", "--verify", "HEAD"}, kEntryLimits, token);
      return head && head->status == 1;
    }

    ReadFailure failureOf(const RunFailure& failure) {
      const auto problem = failure.problem == RunProblem::TooMuch ? ReadProblem::TooLarge
          : failure.problem == RunProblem::TooLong                ? ReadProblem::TooLong
          : failure.problem == RunProblem::Cancelled              ? ReadProblem::Cancelled
                                                                  : ReadProblem::Failed;
      return {.problem = problem, .detail = failure.detail};
    }

    // The path a staged rename gives this file in the last commit; empty when git names none, or not in time.
    std::string renamedFrom(const FileStatus& status, const CancelToken& token) {
      const auto listed =
          run(status.root,
              {"diff-index", "--cached", "--diff-filter=R", "--find-renames", "-l1000", "-z", "--name-status",
               "--no-ext-diff", "--no-textconv", "--ignore-submodules=all", "--no-relative", "HEAD", "--"},
              kRenameLimits, token);
      if (!listed || listed->status != 0) {
        return {};
      }
      // Each is a status, the older path and the newer one, all ended by a zero.
      std::string_view left = listed->bytes;
      const auto next = [&] {
        const auto end = std::min(left.find('\0'), left.size());
        const auto word = left.substr(0, end);
        left.remove_prefix(std::min(end + 1, left.size()));
        return word;
      };
      while (!left.empty()) {
        next();
        const auto older = next();
        if (next() == status.path.string()) {
          return std::string(older);
        }
      }
      return {};
    }
  } // namespace

  FileStatus examine(const std::filesystem::path& file, const CancelToken& token) {
    FileStatus out;
    std::error_code error;
    const auto real = std::filesystem::canonical(file, error);
    if (error || std::ranges::contains(real, std::filesystem::path(".git"))) {
      return out;
    }
    auto root = real.parent_path();
    while (!marksRepository(root / ".git")) {
      if (root == root.parent_path()) {
        return out;
      }
      root = root.parent_path();
    }
    out.root = root;
    out.path = real.lexically_relative(root);
    out.state = FileState::Unknown;
    const auto listed =
        run(root, {"ls-tree", "--full-tree", "-z", "-l", "HEAD", "--", out.path.string()}, kEntryLimits, token);
    if (!listed) {
      out.detail = listed.error().detail;
      return out;
    }
    if (listed->status != 0) {
      if (hasNoCommit(root, token)) {
        out.state = FileState::New;
      } else {
        out.detail = listed->complaint;
      }
      return out;
    }
    const auto entry = entryOf(listed->bytes, out.path.string());
    if (!entry || entry->kind != "blob" || entry->mode == "120000") {
      out.state = FileState::New; // nothing, or a folder, a submodule or a link where the file is now
      return out;
    }
    if (!entry->size) {
      out.detail = "the repository does not hold the committed version";
      return out;
    }
    out.object = entry->object;
    out.size = *entry->size;
    out.state = FileState::Changed;
    const auto size = std::filesystem::file_size(real, error);
    if (!error && size == out.size && size <= kHashLimit && objectName(real, size, out.object.size()) == out.object) {
      out.state = FileState::Unchanged;
    }
    return out;
  }

  std::expected<Committed, ReadFailure>
  readCommitted(const FileStatus& status, std::size_t limit, const CancelToken& token) {
    Committed out;
    auto object = status.object;
    if (object.empty()) {
      const auto older = status.state == FileState::New ? renamedFrom(status, token) : std::string{};
      if (token.cancelled()) {
        return std::unexpected(ReadFailure{.problem = ReadProblem::Cancelled, .detail = {}});
      }
      if (older.empty()) {
        return out;
      }
      out.renamedFrom = older;
      object = "HEAD:" + older;
    } else if (status.size > limit) {
      return std::unexpected(ReadFailure{.problem = ReadProblem::TooLarge, .detail = {}});
    }
    auto read = run(status.root, {"cat-file", "blob", object}, {.output = limit, .time = kReadTime}, token);
    if (!read) {
      return std::unexpected(failureOf(read.error()));
    }
    if (read->status != 0) {
      return std::unexpected(ReadFailure{.problem = ReadProblem::Missing, .detail = std::move(read->complaint)});
    }
    out.bytes = std::move(read->bytes);
    return out;
  }
} // namespace luciole::git
