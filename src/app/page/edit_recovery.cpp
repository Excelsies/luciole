#include "app/page/edit_recovery.h"

#include "i18n/i18n.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <optional>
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

  std::expected<std::string, std::string> writeRescuedCopy(const Location& file, const std::string& bytes) {
    const auto native = file.nativePath();
    if (!native) {
      return std::unexpected(i18n::tr("editing.save.not-local"));
    }
    const std::filesystem::path path(*native);
    for (int number = 1; number <= kMostCopies; ++number) {
      const auto mark = number == 1 ? std::string(" (rescued)") : std::format(" (rescued {})", number);
      auto name = path.stem().native() + mark + path.extension().native();
      const auto target = path.parent_path() / name;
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
      return name;
    }
    return std::unexpected(reasonOf(EEXIST));
  }
} // namespace luciole
