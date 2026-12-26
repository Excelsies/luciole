#include "fs/user_file_save.h"

#include "fs/background_job.h"
#include "fs/open_below.h"
#include "fs/open_path_guard.h"
#include "fs/posix_fd.h"
#include "fs/user_file_attributes.h"
#include "fs/user_file_save_result.h"
#include "i18n/i18n.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <functional>
#include <mutex>
#include <string_view>
#include <sys/random.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace {
  using luciole::Fd;
  using luciole::UserFileIdentity;
  using luciole::UserFileSaveResult;
  using Status = luciole::UserFileSaveStatus;
  using luciole::copyUserFileAttributes;
  using luciole::identityOf;
  using luciole::openBelow;
  using luciole::user_file_save::failure;
  using luciole::user_file_save::refusal;
  using luciole::user_file_save::refuse;
  using luciole::user_file_save::systemMessage;

  constexpr std::size_t kChunk = 1024 * 1024;
  // Small enough that a cancelled read of a file of a few hundred KiB stops before its end.
  constexpr std::size_t kReadChunk = std::size_t{64} * 1024;
  // Retries of one call interrupted by a signal.
  constexpr int kMaxRetries = 64;
  constexpr int kMaxNameAttempts = 32;

  ssize_t retryInterrupted(const std::function<ssize_t()>& call) {
    auto result = call();
    for (int attempt = 1; attempt < kMaxRetries && result < 0 && errno == EINTR; ++attempt) {
      result = call();
    }
    return result;
  }

  // Writes everything, checking the token between chunks; 0 on success, else the errno value or ECANCELED.
  int writeAll(int fd, std::string_view bytes, const luciole::CancelToken& token) {
    // Bounded: each pass writes at least one byte or returns.
    while (!bytes.empty()) {
      if (token.cancelled()) {
        return ECANCELED;
      }
      const auto size = std::min(bytes.size(), kChunk);
      const auto count = retryInterrupted([&] { return ::write(fd, bytes.data(), size); });
      if (count <= 0) {
        return count == 0 ? EIO : errno;
      }
      bytes.remove_prefix(static_cast<std::size_t>(count));
    }
    return 0;
  }

  // A file in the target's folder that is removed again unless it was renamed over the target.
  class TemporaryFile {
  public:
    explicit TemporaryFile(int folder) : m_folder(folder) {}
    ~TemporaryFile() {
      if (!m_name.empty()) {
        ::unlinkat(m_folder, m_name.c_str(), 0);
      }
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    std::optional<UserFileSaveResult> create() {
      for (int attempt = 0; attempt < kMaxNameAttempts; ++attempt) {
        std::array<std::uint8_t, 8> nonce{};
        const auto filled = retryInterrupted([&] { return ::getrandom(nonce.data(), nonce.size(), GRND_NONBLOCK); });
        if (filled != static_cast<ssize_t>(nonce.size())) {
          return failure("editing.write.temp-name-failed", filled < 0 ? errno : EIO);
        }
        std::uint64_t value = 0;
        for (const auto byte : nonce) {
          value = (value << 8U) | byte;
        }
        auto name = std::format(".luciole-save-{:016x}", value); // check-i18n:ignore-line
        const int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW | O_NOCTTY;
        const int fd = ::openat(m_folder, name.c_str(), flags, 0600);
        if (fd >= 0) {
          m_name = std::move(name);
          m_file = Fd(fd);
          return std::nullopt;
        }
        if (errno != EEXIST) {
          return refusal(Status::ReadOnlyFolder, "editing.write.create-failed", errno);
        }
      }
      return refuse(Status::Failed, i18n::tr("editing.write.temp-name-taken"));
    }

    int fd() const { return m_file.get(); }
    const std::string& name() const { return m_name; }
    // After the rename the name belongs to the saved file.
    void keep() { m_name.clear(); }
    int close() { return m_file.close(); }

  private:
    int m_folder;
    std::string m_name;
    Fd m_file;
  };

  struct Target {
    Fd folder;
    std::string name;
    Fd file;
    struct stat info{};
    // The file is exactly the revision expected, the status-change time included.
    bool exact = true;
    // Of a file that is to stay below a folder: that one, and the name its own folder has in it.
    Fd root;
    std::string below;
    // Of any other: the name it was opened by, and its place.
    std::filesystem::path openedBy;
    std::filesystem::path place;
  };

  UserFileSaveResult changedTo(const struct stat& there) {
    auto result = refuse(Status::ChangedOnDisk, i18n::tr("editing.write.changed-since-read"));
    result.found = identityOf(there);
    return result;
  }

  UserFileSaveResult changedToNone() {
    auto result = refuse(Status::ChangedOnDisk, i18n::tr("editing.write.changed-since-read"));
    result.missing = true;
    return result;
  }

  // The refusal when the name no longer leads to the place, or that cannot be told.
  std::optional<UserFileSaveResult> ledAway(const std::filesystem::path& path, const std::filesystem::path& place) {
    const auto now = luciole::placeOf(path);
    if (!now) {
      return failure("editing.write.resolve-failed", now.error().value());
    }
    if (*now != place) {
      return refuse(Status::LeadsElsewhere, luciole::leadsElsewhere(*now));
    }
    return std::nullopt;
  }

  // Opens the folder of the file, or of the target of a link.
  std::expected<Target, UserFileSaveResult>
  locate(const std::filesystem::path& path, const std::filesystem::path& place) {
    if (auto refused = ledAway(path, place)) {
      return std::unexpected(std::move(*refused));
    }
    Target target{
        .folder = Fd(),
        .name = place.filename().native(),
        .file = Fd(),
        .root = Fd(),
        .below = {},
        .openedBy = path,
        .place = place
    };
    if (target.name.empty()) {
      return std::unexpected(refuse(Status::NotRegularFile, i18n::tr("editing.write.not-regular")));
    }
    target.folder = Fd(::open(place.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!target.folder.valid()) {
      return std::unexpected(errno == ENOENT ? changedToNone() : failure("editing.write.folder-open-failed", errno));
    }
    return target;
  }

  constexpr int kOpenFolder = O_RDONLY | O_DIRECTORY;

  std::expected<Target, UserFileSaveResult> locateBelow(const std::filesystem::path& root, const std::string& name) {
    Target target{.folder = Fd(), .name = {}, .file = Fd(), .root = Fd(), .below = {}, .openedBy = {}, .place = {}};
    target.root = Fd(::open(root.c_str(), kOpenFolder | O_CLOEXEC));
    if (!target.root.valid()) {
      return std::unexpected(errno == ENOENT ? changedToNone() : failure("editing.write.folder-open-failed", errno));
    }
    const auto end = name.rfind('/');
    target.below = end == std::string::npos ? "." : name.substr(0, end);
    target.name = name.substr(end + 1); // all of it without a folder
    auto folder = openBelow(target.root.get(), target.below, kOpenFolder);
    if (!folder) {
      return std::unexpected(
          luciole::saysNotThere(folder.error()) ? changedToNone()
                                                : failure("editing.write.folder-open-failed", folder.error())
      );
    }
    target.folder = std::move(*folder);
    return target;
  }

  // Whether the folder it was opened in no longer is the one of that name below the root, or that cannot be told.
  bool movedAway(const Target& target) {
    if (!target.root.valid()) {
      return false;
    }
    const auto now = openBelow(target.root.get(), target.below, kOpenFolder);
    struct stat before{};
    struct stat after{};
    return !now
        || ::fstat(target.folder.get(), &before) != 0
        || ::fstat(now->get(), &after) != 0
        || !luciole::sameIdentity(before, after);
  }

  // With no expected revision, any revision of the file is accepted.
  std::expected<Target, UserFileSaveResult>
  openTarget(std::expected<Target, UserFileSaveResult> located, const std::optional<UserFileIdentity>& expected) {
    if (!located) {
      return located;
    }
    auto target = std::move(*located);
    if (::fstatat(target.folder.get(), target.name.c_str(), &target.info, AT_SYMLINK_NOFOLLOW) != 0) {
      return std::unexpected(errno == ENOENT ? changedToNone() : failure("editing.write.inspect-failed", errno));
    }
    // A link here appeared after the path was resolved; it is refused like any other non-regular file.
    if (!S_ISREG(target.info.st_mode)) {
      return std::unexpected(refuse(Status::NotRegularFile, i18n::tr("editing.write.not-regular")));
    }
    if (target.info.st_nlink > 1) {
      return std::unexpected(
          refuse(Status::HardLinked, i18n::tr("editing.write.hard-links", "count", target.info.st_nlink))
      );
    }
    if (expected && !sameRevision(identityOf(target.info), *expected)) {
      return std::unexpected(changedTo(target.info));
    }
    target.exact = !expected || identityOf(target.info) == *expected;
    const int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY;
    target.file = Fd(::openat(target.folder.get(), target.name.c_str(), flags));
    struct stat opened{};
    if (!target.file.valid() || ::fstat(target.file.get(), &opened) != 0) {
      return std::unexpected(failure("editing.write.open-failed", errno));
    }
    if (expected && !sameRevision(identityOf(opened), *expected)) {
      return std::unexpected(changedTo(opened));
    }
    target.exact = target.exact && (!expected || identityOf(opened) == *expected);
    return target;
  }

  std::optional<UserFileSaveResult> checkWritable(const Target& target) {
    if (::faccessat(target.folder.get(), ".", W_OK | X_OK, AT_EACCESS) != 0) {
      return refusal(Status::ReadOnlyFolder, "editing.write.folder-read-only", errno);
    }
    if (::faccessat(target.folder.get(), target.name.c_str(), W_OK, AT_EACCESS) != 0) {
      return refusal(Status::ReadOnlyFile, "editing.write.read-only", errno);
    }
    // The access check passes an append-only file, which the rename would still refuse.
    struct statx attributes{};
    if (::statx(target.file.get(), "", AT_EMPTY_PATH, 0, &attributes) != 0) {
      return failure("editing.write.inspect-failed", errno);
    }
    const std::uint64_t fixed = STATX_ATTR_APPEND | STATX_ATTR_IMMUTABLE;
    if ((attributes.stx_attributes & attributes.stx_attributes_mask & fixed) != 0) {
      return refuse(Status::ReadOnlyFile, i18n::tr("editing.write.immutable"));
    }
    return std::nullopt;
  }

  // Owner, group, attributes and mode, in that order: a change of owner clears set-ID bits and capabilities.
  std::optional<UserFileSaveResult> copyMetadata(const Target& target, int temporary) {
    if (::fchown(temporary, target.info.st_uid, target.info.st_gid) != 0) {
      return refusal(Status::OwnerNotKept, "editing.write.owner-not-kept", errno);
    }
    if (auto refused = copyUserFileAttributes(target.file.get(), temporary)) {
      return refused;
    }
    const auto mode = target.info.st_mode & 07777;
    struct stat written{};
    if (::fchmod(temporary, mode) != 0 || ::fstat(temporary, &written) != 0) {
      return failure("editing.write.permissions-failed", errno);
    }
    if ((written.st_mode & 07777) != mode
        || written.st_uid != target.info.st_uid
        || written.st_gid != target.info.st_gid) {
      return refuse(Status::OwnerNotKept, i18n::tr("editing.write.permissions-not-kept"));
    }
    return std::nullopt;
  }

  // After the rename: the revision saved, and whether it is on the disk.
  UserFileSaveResult finish(int folder, TemporaryFile& temporary) {
    temporary.keep();
    struct stat saved{};
    if (::fstat(temporary.fd(), &saved) != 0) {
      return failure("editing.write.replaced-inspect-failed", errno);
    }
    UserFileSaveResult result{.status = Status::Saved, .identity = identityOf(saved), .message = {}};
    if (retryInterrupted([&] { return ::fsync(folder); }) != 0) {
      result.status = Status::SavedNotFlushed;
      result.message = i18n::tr("editing.write.folder-sync-failed", "reason", systemMessage(errno));
    } else if (temporary.close() != 0) {
      result.status = Status::SavedNotFlushed;
      result.message = i18n::tr("editing.write.close-failed", "reason", systemMessage(errno));
    }
    return result;
  }

  // Makes the last identity check and the rename one step for every save in this process.
  std::mutex replaceMutex;

  UserFileSaveResult replace(const Target& target, TemporaryFile& temporary, const UserFileIdentity& expected) {
    {
      const std::scoped_lock lock(replaceMutex);
      if (!target.root.valid()) {
        if (auto refused = ledAway(target.openedBy, target.place)) {
          return std::move(*refused);
        }
      }
      struct stat current{};
      const bool there = ::fstatat(target.folder.get(), target.name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0;
      const bool missing = !there && errno == ENOENT;
      if (!there || !S_ISREG(current.st_mode) || current.st_nlink != 1 || identityOf(current) != expected) {
        auto result = refuse(Status::ChangedOnDisk, i18n::tr("editing.write.changed-while-saving"));
        result.missing = missing;
        result.found = there ? std::optional(identityOf(current)) : std::nullopt;
        return result;
      }
      if (movedAway(target)) {
        return refuse(Status::ChangedOnDisk, i18n::tr("editing.write.changed-while-saving"));
      }
      if (::renameat(target.folder.get(), temporary.name().c_str(), target.folder.get(), target.name.c_str()) != 0) {
        return refusal(Status::ReadOnlyFolder, "editing.write.replace-failed", errno);
      }
    }
    return finish(target.folder.get(), temporary);
  }

  // The bytes under the temporary name, on the disk. None when that worked.
  std::optional<UserFileSaveResult>
  fill(const TemporaryFile& temporary, std::string_view bytes, const luciole::CancelToken& token) {
    const int error = writeAll(temporary.fd(), bytes, token);
    if (error == 0) {
      return std::nullopt;
    }
    return error == ECANCELED ? refuse(Status::Cancelled, i18n::tr("common.cancelled-message"))
                              : failure("editing.write.write-failed", error);
  }

  std::optional<UserFileSaveResult> flush(const TemporaryFile& temporary, const luciole::CancelToken& token) {
    if (retryInterrupted([&] { return ::fsync(temporary.fd()); }) != 0) {
      return failure("editing.write.sync-failed", errno);
    }
    if (token.cancelled()) {
      return refuse(Status::Cancelled, i18n::tr("common.cancelled-message"));
    }
    return std::nullopt;
  }

  UserFileSaveResult saveOver(
      std::expected<Target, UserFileSaveResult> target, std::string_view bytes, const UserFileIdentity& expected,
      const luciole::CancelToken& token
  ) {
    if (!target) {
      return std::move(target.error());
    }
    // Read-only is reported before a changed status-change time, which a change of permissions alone causes.
    if (auto refused = checkWritable(*target)) {
      return std::move(*refused);
    }
    if (!target->exact) {
      return changedTo(target->info);
    }
    TemporaryFile temporary(target->folder.get());
    if (auto refused = temporary.create()) {
      return std::move(*refused);
    }
    if (auto failed = fill(temporary, bytes, token)) {
      return std::move(*failed);
    }
    if (auto refused = copyMetadata(*target, temporary.fd())) {
      return std::move(*refused);
    }
    if (auto failed = flush(temporary, token)) {
      return std::move(*failed);
    }
    return replace(*target, temporary, expected);
  }

  // The answer of a job that saves, also when it was cancelled before it started or threw.
  UserFileSaveResult resultOf(luciole::JobResult<UserFileSaveResult> reply) {
    if (reply) {
      return std::move(*reply);
    }
    const auto cancelled = reply.error().kind == luciole::FileErrorKind::Cancelled;
    return refuse(cancelled ? Status::Cancelled : Status::Failed, std::move(reply.error().message));
  }

  luciole::FileError cancelledError() {
    return {.kind = luciole::FileErrorKind::Cancelled, .message = i18n::tr("common.cancelled-message")};
  }

  luciole::FileError readError(luciole::FileErrorKind kind, std::string message) {
    return {.kind = kind, .message = std::move(message)};
  }
} // namespace

UserFileIdentity luciole::identityOf(const struct stat& info) {
  return {
      .device = static_cast<std::uint64_t>(info.st_dev),
      .inode = static_cast<std::uint64_t>(info.st_ino),
      .size = static_cast<std::uint64_t>(info.st_size),
      .modifiedSeconds = info.st_mtim.tv_sec,
      .modifiedNanoseconds = info.st_mtim.tv_nsec,
      .changedSeconds = info.st_ctim.tv_sec,
      .changedNanoseconds = info.st_ctim.tv_nsec,
  };
}

bool luciole::sameRevision(UserFileIdentity found, const UserFileIdentity& expected) {
  found.changedSeconds = expected.changedSeconds;
  found.changedNanoseconds = expected.changedNanoseconds;
  return found == expected;
}

std::expected<luciole::UserFileContent, luciole::FileError>
luciole::readUserFile(const Location& location, std::size_t limit, const CancelToken& token) {
  if (token.cancelled()) {
    return std::unexpected(cancelledError());
  }
  const auto path = location.isNative() ? location.nativePath() : std::nullopt;
  if (!path) {
    return std::unexpected(readError(FileErrorKind::Unsupported, i18n::tr("editing.read.not-local")));
  }
  const OpenPathGuard reading(*path);
  struct stat named{};
  if (::stat(path->c_str(), &named) != 0) {
    return std::unexpected(errnoError(errno));
  }
  if (!S_ISREG(named.st_mode)) {
    return std::unexpected(readError(FileErrorKind::Unsupported, i18n::tr("editing.read.not-regular")));
  }
  const Fd file(::open(path->c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
  struct stat before{};
  if (!file.valid() || ::fstat(file.get(), &before) != 0) {
    return std::unexpected(errnoError(errno));
  }
  if (!S_ISREG(before.st_mode) || before.st_dev != named.st_dev || before.st_ino != named.st_ino) {
    return std::unexpected(readError(FileErrorKind::Changed, i18n::tr("editing.read.replaced")));
  }
  UserFileContent content;
  content.bytes.reserve(std::min(limit, static_cast<std::size_t>(before.st_size)));
  // Bounded by limit: each pass adds at least one byte or ends.
  while (content.bytes.size() < limit) {
    if (token.cancelled()) {
      return std::unexpected(cancelledError());
    }
    const auto start = content.bytes.size();
    const auto want = std::min(kReadChunk, limit - start);
    content.bytes.resize(start + want);
    const auto count = retryInterrupted([&] { return ::read(file.get(), content.bytes.data() + start, want); });
    content.bytes.resize(start + static_cast<std::size_t>(std::max<ssize_t>(count, 0)));
    if (count <= 0) {
      if (count < 0) {
        return std::unexpected(errnoError(errno));
      }
      break;
    }
  }
  if (content.bytes.size() == limit) {
    char extra = 0;
    const auto count = retryInterrupted([&] { return ::read(file.get(), &extra, 1); });
    if (count < 0) {
      return std::unexpected(errnoError(errno));
    }
    content.truncated = count > 0;
  }
  struct stat after{};
  if (::fstat(file.get(), &after) != 0) {
    return std::unexpected(errnoError(errno));
  }
  content.identity = identityOf(after);
  content.mode = after.st_mode & 07777;
  auto place = placeOf(*path);
  const auto isThisFile = [&](const std::filesystem::path& at) {
    return ::stat(at.c_str(), &named) == 0 && sameIdentity(named, after);
  };
  const bool told = place && isThisFile(*place);
  // The path of the place may be of another file, or of none, while the name still leads to this one: under /proc for a
  // process that sees other mounts, or for a deleted file. Without a place the file can be read and is never saved.
  if (content.identity != identityOf(before) || (!told && !isThisFile(*path))) {
    return std::unexpected(readError(FileErrorKind::Changed, i18n::tr("editing.read.changed")));
  }
  if (told) {
    content.place = std::move(*place);
  }
  return content;
}

luciole::UserFileSaveResult luciole::saveUserFile(
    const UserFilePlace& file, std::string_view bytes, const UserFileIdentity& expected, const CancelToken& token
) {
  if (token.cancelled()) {
    return refuse(Status::Cancelled, i18n::tr("common.cancelled-message"));
  }
  const auto path = file.location.isNative() ? file.location.nativePath() : std::nullopt;
  if (!path) {
    return refuse(Status::NotLocal, i18n::tr("editing.write.not-local"));
  }
  return saveOver(openTarget(locate(*path, file.place), expected), bytes, expected, token);
}

luciole::UserFileSaveResult luciole::saveUserFileBelow(
    const std::filesystem::path& root, const std::string& name, std::string_view bytes,
    const UserFileIdentity& expected, const CancelToken& token
) {
  if (token.cancelled()) {
    return refuse(Status::Cancelled, i18n::tr("common.cancelled-message"));
  }
  return saveOver(openTarget(locateBelow(root, name), expected), bytes, expected, token);
}

luciole::UserFileSaveResult luciole::createUserFile(
    const UserFilePlace& file, std::string_view bytes, std::uint32_t mode, const CancelToken& token
) {
  const auto path = file.location.isNative() ? file.location.nativePath() : std::nullopt;
  if (!path) {
    return refuse(Status::NotLocal, i18n::tr("editing.write.not-local"));
  }
  if (auto refused = ledAway(*path, file.place)) {
    return std::move(*refused);
  }
  const Fd folder(::open(file.place.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (!folder.valid()) {
    return failure("editing.write.folder-open-failed", errno);
  }
  TemporaryFile temporary(folder.get());
  if (auto refused = temporary.create()) {
    return std::move(*refused);
  }
  if (auto failed = fill(temporary, bytes, token)) {
    return std::move(*failed);
  }
  if (::fchmod(temporary.fd(), mode & 0777U) != 0) {
    return failure("editing.write.permissions-failed", errno);
  }
  if (auto failed = flush(temporary, token)) {
    return std::move(*failed);
  }
  if (auto refused = ledAway(*path, file.place)) {
    return std::move(*refused);
  }
  const auto name = file.place.filename();
  if (renameNoReplace(folder.get(), temporary.name().c_str(), folder.get(), name.c_str()) != 0) {
    if (errno != EEXIST) {
      return refusal(Status::ReadOnlyFolder, "editing.write.create-failed", errno);
    }
    struct stat there{};
    return ::fstatat(folder.get(), name.c_str(), &there, AT_SYMLINK_NOFOLLOW) == 0
        ? changedTo(there)
        : refuse(Status::ChangedOnDisk, i18n::tr("editing.write.changed-since-read"));
  }
  return finish(folder.get(), temporary);
}

luciole::UserFileSaveResult luciole::lookAtUserFile(const UserFilePlace& file) {
  const auto path = file.location.isNative() ? file.location.nativePath() : std::nullopt;
  if (!path) {
    return refuse(Status::NotLocal, i18n::tr("editing.write.not-local"));
  }
  const auto target = openTarget(locate(*path, file.place), std::nullopt);
  return target ? changedTo(target->info) : target.error();
}

std::optional<luciole::UserFileSaveResult> luciole::userFileSaveRefusal(const Location& location) {
  const auto path = location.isNative() ? location.nativePath() : std::nullopt;
  if (!path) {
    return refuse(Status::NotLocal, i18n::tr("editing.write.not-local"));
  }
  const auto place = placeOf(*path);
  if (!place) {
    return failure("editing.write.resolve-failed", place.error().value());
  }
  const auto target = openTarget(locate(*path, *place), std::nullopt);
  if (!target) {
    return target.error();
  }
  return checkWritable(*target);
}

void luciole::startUserFileRead(
    Location location, std::size_t limit, const CancelToken& token,
    std::move_only_function<void(std::expected<UserFileContent, FileError>)> done
) {
  runJob<UserFileContent>(
      token,
      [location = std::move(location), limit, token] {
        auto content = readUserFile(location, limit, token);
        if (!content) {
          throw FileErrorException(std::move(content.error()));
        }
        return std::move(*content);
      },
      std::move(done)
  );
}

void luciole::startUserFileSave(
    UserFilePlace file, std::string bytes, UserFileIdentity expected, const CancelToken& token,
    std::move_only_function<void(UserFileSaveResult)> done
) {
  runJob<UserFileSaveResult>(
      token,
      [file = std::move(file), bytes = std::move(bytes), expected, token] {
        return saveUserFile(file, bytes, expected, token);
      },
      [done = std::move(done)](JobResult<UserFileSaveResult> reply) mutable { done(resultOf(std::move(reply))); }
  );
}

void luciole::startUserFileSaveBelow(
    std::filesystem::path root, std::string name, std::string bytes, UserFileIdentity expected,
    const CancelToken& token, std::move_only_function<void(UserFileSaveResult)> done
) {
  runJob<UserFileSaveResult>(
      token,
      [root = std::move(root), name = std::move(name), bytes = std::move(bytes), expected, token] {
        return saveUserFileBelow(root, name, bytes, expected, token);
      },
      [done = std::move(done)](JobResult<UserFileSaveResult> reply) mutable { done(resultOf(std::move(reply))); }
  );
}

void luciole::startUserFileCreate(
    UserFilePlace file, std::string bytes, std::uint32_t mode, const CancelToken& token,
    std::move_only_function<void(UserFileSaveResult)> done
) {
  runJob<UserFileSaveResult>(
      token,
      [file = std::move(file), bytes = std::move(bytes), mode, token] {
        return createUserFile(file, bytes, mode, token);
      },
      [done = std::move(done)](JobResult<UserFileSaveResult> reply) mutable { done(resultOf(std::move(reply))); }
  );
}

void luciole::startUserFileLook(UserFilePlace file, std::move_only_function<void(UserFileSaveResult)> done) {
  runJob<UserFileSaveResult>(
      CancelToken{}, [file = std::move(file)] { return lookAtUserFile(file); },
      [done = std::move(done)](JobResult<UserFileSaveResult> reply) mutable { done(resultOf(std::move(reply))); }
  );
}
