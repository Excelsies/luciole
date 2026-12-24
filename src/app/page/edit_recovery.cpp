#include "app/page/edit_recovery.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <optional>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace luciole {
  namespace {
    constexpr int kMostCopies = 100;

    std::string reasonOf(int error) { return std::strerror(error); }

    // The reason when not everything was written.
    std::optional<std::string> writeAll(int fd, const std::string& bytes) {
      std::size_t at = 0;
      while (at < bytes.size()) {
        const auto count = ::write(fd, bytes.data() + at, bytes.size() - at);
        if (count < 0 && errno == EINTR) {
          continue;
        }
        if (count <= 0) {
          return reasonOf(count < 0 ? errno : ENOSPC);
        }
        at += static_cast<std::size_t>(count);
      }
      return std::nullopt;
    }

    // The first bytes of `text`, at most this many, without a part of a character at the end.
    std::string_view startOf(std::string_view text, std::size_t most) {
      if (text.size() <= most) {
        return text;
      }
      const auto continues = [&](std::size_t at) { return (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U; };
      auto end = most;
      while (end > 0 && most - end < 3 && continues(end)) {
        --end;
      }
      return text.substr(0, continues(end) ? most : end); // a name need not be UTF-8
    }

    // `path`'s name with `mark` before its extension, in at most `most` bytes.
    std::string markedName(const std::filesystem::path& path, std::string_view mark, std::size_t most) {
      const auto room = most - std::min(most, mark.size());
      const auto wholeEnd = path.extension().native();
      const auto end = startOf(wholeEnd, room / 2);
      const auto wholeStem = path.stem().native();
      return std::format("{}{}{}", startOf(wholeStem, room - end.size()), mark, end);
    }

    // A new file named like `path` in `folder`.
    std::expected<std::filesystem::path, std::string>
    writeMarked(const std::filesystem::path& folder, const std::filesystem::path& path, const std::string& bytes) {
      const auto limit = ::pathconf(folder.c_str(), _PC_NAME_MAX);
      const auto most = limit > 0 ? static_cast<std::size_t>(limit) : std::size_t{NAME_MAX};
      for (int number = 1; number <= kMostCopies; ++number) {
        const auto mark = number == 1 ? std::string(" (rescued)") : std::format(" (rescued {})", number);
        auto target = folder / markedName(path, mark, most);
        const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0 && errno == EEXIST) {
          continue;
        }
        if (fd < 0) {
          return std::unexpected(reasonOf(errno));
        }
        auto wrong = writeAll(fd, bytes);
        if (!wrong && ::fsync(fd) != 0) {
          wrong = reasonOf(errno);
        }
        if (::close(fd) != 0 && !wrong) {
          wrong = reasonOf(errno);
        }
        if (wrong) {
          (void)::unlink(target.c_str());
          return std::unexpected(std::move(*wrong));
        }
        return target;
      }
      return std::unexpected(reasonOf(EEXIST));
    }
  } // namespace

  std::expected<std::shared_ptr<const RecoveryCopy>, std::string>
  RecoveryCopy::write(const std::filesystem::path& directory, const std::string& bytes) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
      return std::unexpected(error.message());
    }
    std::string name = directory / "recovery-XXXXXX";
    const int fd = ::mkostemp(name.data(), O_CLOEXEC); // for its owner only
    if (fd < 0) {
      return std::unexpected(reasonOf(errno));
    }
    std::shared_ptr<RecoveryCopy> copy(new RecoveryCopy(fd));
    if (::unlink(name.c_str()) != 0) {
      return std::unexpected(reasonOf(errno));
    }
    if (auto wrong = writeAll(fd, bytes)) {
      return std::unexpected(std::move(*wrong));
    }
    copy->m_size = bytes.size();
    return copy;
  }

  RecoveryCopy::~RecoveryCopy() { ::close(m_fd); }

  std::expected<std::string, std::string> RecoveryCopy::read() const {
    std::string bytes(m_size, '\0');
    std::size_t at = 0;
    while (at < m_size) {
      const auto count = ::pread(m_fd, bytes.data() + at, m_size - at, static_cast<off_t>(at));
      if (count < 0 && errno == EINTR) {
        continue;
      }
      if (count <= 0) {
        return std::unexpected(reasonOf(count < 0 ? errno : EIO));
      }
      at += static_cast<std::size_t>(count);
    }
    return bytes;
  }

  std::expected<RescuedCopy, std::string>
  writeRescuedCopy(const Location& file, const std::string& bytes, const std::filesystem::path& otherwise) {
    const auto native = file.nativePath();
    const std::filesystem::path path(native ? *native : file.basename().value_or("text"));
    auto beside =
        native ? writeMarked(path.parent_path(), path, bytes) : std::unexpected(i18n::tr("editing.save.not-local"));
    if (beside) {
      return RescuedCopy{.path = std::move(*beside), .notBeside = {}};
    }
    std::error_code error;
    std::filesystem::create_directories(otherwise, error); // when that fails, so does the write
    auto elsewhere = writeMarked(otherwise, path, bytes);
    if (!elsewhere) {
      return std::unexpected(std::move(beside.error()));
    }
    return RescuedCopy{.path = std::move(*elsewhere), .notBeside = std::move(beside.error())};
  }
} // namespace luciole
