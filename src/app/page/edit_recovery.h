#pragma once

#include "fs/location.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>

namespace luciole {
  // A copy of an edited text on disk, for an editor whose text is in another process. The file has no name: only this
  // object reaches it, and it is gone with the object or with this process. Not flushed to the disk by force. The
  // functions block; call them on a worker.
  class RecoveryCopy {
  public:
    // In `directory`, which is made when it is not there. The reason when it could not be written whole.
    static std::expected<std::shared_ptr<const RecoveryCopy>, std::string>
    write(const std::filesystem::path& directory, const std::string& bytes);

    ~RecoveryCopy();
    RecoveryCopy(const RecoveryCopy&) = delete;
    RecoveryCopy& operator=(const RecoveryCopy&) = delete;
    RecoveryCopy(RecoveryCopy&&) = delete;
    RecoveryCopy& operator=(RecoveryCopy&&) = delete;

    std::expected<std::string, std::string> read() const;

  private:
    explicit RecoveryCopy(int fd) : m_fd(fd) {}

    int m_fd;
    std::size_t m_size = 0;
  };

  struct RescuedCopy {
    std::filesystem::path path;
    std::string notBeside; // why it is in the other folder; empty when it is beside the file
  };

  // Blocking; run on a worker. Writes `bytes` to a new file beside `file`, for its owner only, or in `otherwise`, which
  // is made when it is not there, if that cannot be. It is named like the file, whose name is shortened to leave room
  // for the mark. No file that is there is touched. The reason when it could not be written whole; no part of it is
  // left then.
  std::expected<RescuedCopy, std::string>
  writeRescuedCopy(const Location& file, const std::string& bytes, const std::filesystem::path& otherwise);
} // namespace luciole
