#include "fs/user_file_place.h"

#include "fs/filename.h"
#include "i18n/i18n.h"

namespace luciole {
  namespace fs = std::filesystem;

  std::expected<fs::path, std::error_code> placeOf(const fs::path& path) {
    std::error_code error;
    if (auto there = fs::canonical(path, error); !error) {
      return there;
    }
    if (error != std::errc::no_such_file_or_directory) {
      return std::unexpected(error);
    }
    constexpr int kMostLinks = 40; // as the system follows
    auto at = path;
    for (int links = 0; fs::is_symlink(fs::symlink_status(at, error)); ++links) {
      const auto target = links < kMostLinks ? fs::read_symlink(at, error) : fs::path();
      if (error || target.empty()) {
        return std::unexpected(error ? error : std::make_error_code(std::errc::too_many_symbolic_link_levels));
      }
      at = at.parent_path() / target; // which is the target alone when that begins at the root
    }
    const auto folder = fs::weakly_canonical(at.parent_path(), error);
    if (error) {
      return std::unexpected(error);
    }
    return folder / at.filename();
  }

  std::string leadsElsewhere(const fs::path& place) {
    return i18n::tr("editing.write.leads-elsewhere", "place", filenameDisplayText(place.native()));
  }
} // namespace luciole
