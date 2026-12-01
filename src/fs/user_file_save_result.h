#pragma once

#include "fs/user_file_save.h"
#include "i18n/i18n.h"

#include <cerrno>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// The results the save code builds for a refusal or a failed system call; shared by the files that write.
namespace luciole::user_file_save {
  inline std::string systemMessage(int error) { return std::error_code(error, std::generic_category()).message(); }

  inline UserFileSaveResult refuse(UserFileSaveStatus status, std::string message) {
    return {.status = status, .identity = std::nullopt, .message = std::move(message)};
  }

  // `operationKey` names a sentence that ends in the system's reason: "Cannot open the file: {reason}".
  inline UserFileSaveResult failure(std::string_view operationKey, int error) {
    const auto status = error == ENOSPC || error == EDQUOT ? UserFileSaveStatus::NoSpace : UserFileSaveStatus::Failed;
    return refuse(status, i18n::tr(operationKey, "reason", systemMessage(error)));
  }

  // A permission or read-only filesystem error becomes `denied`; any other error is a failure.
  inline UserFileSaveResult refusal(UserFileSaveStatus denied, std::string_view operationKey, int error) {
    if (error == EACCES || error == EPERM || error == EROFS) {
      return refuse(denied, i18n::tr(operationKey, "reason", systemMessage(error)));
    }
    return failure(operationKey, error);
  }
} // namespace luciole::user_file_save
