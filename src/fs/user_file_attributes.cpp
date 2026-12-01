#include "fs/user_file_attributes.h"

#include "fs/user_file_save_result.h"

#include <algorithm>
#include <cerrno>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/xattr.h>
#include <vector>

namespace luciole {
  namespace {
    using user_file_save::failure;
    using user_file_save::refuse;
    using user_file_save::systemMessage;

    // Retries of a size query that raced a growing attribute list.
    constexpr int kMaxRetries = 64;

    // An attribute value or name list, asked for its size first and asked again when it grew meanwhile.
    std::expected<std::string, int> attributeBytes(const std::function<ssize_t(char*, std::size_t)>& query) {
      for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
        const auto size = query(nullptr, 0);
        if (size <= 0) {
          return size == 0 ? std::expected<std::string, int>(std::string()) : std::unexpected(errno);
        }
        std::string buffer(static_cast<std::size_t>(size), '\0');
        const auto filled = query(buffer.data(), buffer.size());
        if (filled >= 0 || errno != ERANGE) {
          return filled >= 0 ? std::expected<std::string, int>(buffer.substr(0, static_cast<std::size_t>(filled)))
                             : std::unexpected(errno);
        }
      }
      return std::unexpected(ERANGE);
    }

    // Attribute names of an open file; an empty list when the filesystem has none.
    std::expected<std::vector<std::string>, int> attributeNames(int fd) {
      const auto list = attributeBytes([fd](char* buffer, std::size_t size) { return ::flistxattr(fd, buffer, size); });
      if (!list) {
        return list.error() == ENOTSUP ? std::expected<std::vector<std::string>, int>() : std::unexpected(list.error());
      }
      std::vector<std::string> names;
      std::string_view rest = *list;
      // Bounded by the list size: each pass consumes at least one byte.
      while (!rest.empty()) {
        const auto end = std::min(rest.find('\0'), rest.size());
        if (end > 0) {
          names.emplace_back(rest.substr(0, end));
        }
        rest.remove_prefix(std::min(end + 1, rest.size()));
      }
      return names;
    }
  } // namespace

  std::optional<UserFileSaveResult> copyUserFileAttributes(int from, int to) {
    const auto wanted = attributeNames(from);
    const auto present = attributeNames(to);
    if (!wanted || !present) {
      return failure("fs.user-file-save.cannot-list-extended-attributes", wanted ? present.error() : wanted.error());
    }
    for (const auto& name : *present) {
      if (!std::ranges::contains(*wanted, name) && ::fremovexattr(to, name.c_str()) != 0) {
        return refuse(
            UserFileSaveStatus::AttributesNotKept,
            i18n::tr("fs.user-file-save.cannot-remove-name-reason", "name", name, "reason", systemMessage(errno))
        );
      }
    }
    for (const auto& name : *wanted) {
      const auto value = attributeBytes([from, &name](char* buffer, std::size_t size) {
        return ::fgetxattr(from, name.c_str(), buffer, size);
      });
      if (!value || ::fsetxattr(to, name.c_str(), value->data(), value->size(), 0) != 0) {
        const int error = value ? errno : value.error();
        return refuse(
            UserFileSaveStatus::AttributesNotKept,
            i18n::tr("fs.user-file-save.cannot-keep-name-reason", "name", name, "reason", systemMessage(error))
        );
      }
    }
    return std::nullopt;
  }
} // namespace luciole
