#pragma once

#include <Hes/Delta/Global.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace Hes::Delta
{

enum class ErrorCategory : std::uint8_t
{
    None              = 0,
    Usage             = 1,
    InputMismatch     = 2,
    SecurityViolation = 3,
    ResourceOrIo      = 4,
    Cancelled         = 5,
};

enum class ErrorCode : std::uint32_t
{
    None = 0,
    InvalidArgument,
    FeatureDisabled,
    UnsupportedFormat,
    FormatMismatch,
    OutputNotEmpty,
    PatchSha256Mismatch,
    BaseTreeHashMismatch,
    TargetTreeHashMismatch,
    CorruptedPatchFile,
    UnsafePath,
    SymlinkNotAllowed,
    CaseConflictPath,
    ResourceLimitExceeded,
    InsufficientDiskSpace,
    OutOfMemory,
    FileLocked,
    IoError,
    PatchApplyFailed,
    DiffCreateFailed,
    Cancelled,
};

struct Error
{
    ErrorCode     code{ErrorCode::None};
    ErrorCategory category{ErrorCategory::None};
    std::string   message;
};

[[nodiscard]] HES_DELTA_API std::string_view errorCodeName(ErrorCode code) noexcept;
[[nodiscard]] HES_DELTA_API std::string_view errorCategoryName(ErrorCategory category) noexcept;
[[nodiscard]] HES_DELTA_API ErrorCategory    defaultCategoryFor(ErrorCode code) noexcept;

[[nodiscard]] HES_DELTA_API Error makeError(
    ErrorCode code,
    std::string message = {}) noexcept;

[[nodiscard]] HES_DELTA_API Error makeError(
    ErrorCode code,
    ErrorCategory category,
    std::string message) noexcept;

} // namespace Hes::Delta
