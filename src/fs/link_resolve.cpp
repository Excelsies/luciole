#include "fs/link_resolve.h"

#include "fs/file_error.h"
#include "fs/gio_interop.h"
#include "fs/gio_ptr.h"
#include "i18n/i18n.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <sys/stat.h>

namespace luciole {
  namespace {
    constexpr auto kTargetFacts = G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE
        "," G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE "," G_FILE_ATTRIBUTE_ID_FILE "," G_FILE_ATTRIBUTE_ID_FILESYSTEM
        "," G_FILE_ATTRIBUTE_ETAG_VALUE "," G_FILE_ATTRIBUTE_TIME_CHANGED
        ",time::changed-nsec," G_FILE_ATTRIBUTE_TIME_CHANGED_USEC;

    LinkStamp stampOf(const struct stat& info) {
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

    LinkEnd endOf(int error) {
      switch (error) {
      case ENOENT:
      case ENOTDIR:
        return LinkEnd::Missing;
      case ELOOP:
        return LinkEnd::Loop;
      default:
        return LinkEnd::Unreachable;
      }
    }
  } // namespace

  ResolvedLink resolveLink(const Location& link, const CancelToken& token) {
    const auto path = link.isNative() ? link.nativePath() : std::nullopt;
    if (!path) {
      throwFileError(FileErrorKind::InvalidArgument, i18n::tr("fs.link-resolve.only-local-links-are-resolved"));
    }
    const std::unique_ptr<char, decltype(&std::free)> real(::realpath(path->c_str(), nullptr), &std::free);
    if (!real) {
      return {.end = endOf(errno)};
    }
    struct stat info{};
    if (::lstat(real.get(), &info) != 0) {
      return {.end = endOf(errno)};
    }
    if (!S_ISREG(info.st_mode)) {
      return {.end = LinkEnd::NotFile};
    }
    const auto place = Location::fromPath(real.get());
    const GioPtr<GFileInfo> facts(g_file_query_info(
        gioFile(place).get(), kTargetFacts, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, gioCancellable(token), nullptr
    ));
    if (!facts) {
      return {.end = LinkEnd::Unreachable};
    }
    ResolvedLink resolved{
        .end = LinkEnd::File,
        .target =
            DirectoryEntry{
                .place = place,
                .name = std::filesystem::path(real.get()).filename().string(),
                .type = FileType::Regular,
                .size = static_cast<std::uint64_t>(info.st_size),
                .modifiedSeconds = static_cast<std::uint64_t>(info.st_mtim.tv_sec),
            },
        .stamp = stampOf(info),
    };
    auto& target = resolved.target;
    target.contentType = readContentType(facts.get());
    target.setIdentity(readFileIdentity(facts.get()));
    if (const char* etag = g_file_info_get_etag(facts.get())) {
      target.setEtag(etag);
    }
    target.contentRevision = readChangeRevision(facts.get());
    // A target swapped between the two looks is not the file the facts above describe.
    return linkTargetUnchanged(resolved) ? resolved : ResolvedLink{.end = LinkEnd::Unreachable};
  }

  bool linkTargetUnchanged(const ResolvedLink& resolved) {
    const auto path = resolved.target.location().nativePath();
    struct stat info{};
    return path && ::lstat(path->c_str(), &info) == 0 && S_ISREG(info.st_mode) && stampOf(info) == resolved.stamp;
  }
} // namespace luciole
