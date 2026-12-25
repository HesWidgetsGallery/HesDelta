#include <Hes/Delta/Core/Error.h>

#include <utility>

namespace Hes::Delta
{

std::string_view errorCodeName(ErrorCode code) noexcept
{
    switch (code)
    {
    case ErrorCode::None:                   return "None";
    case ErrorCode::InvalidArgument:        return "InvalidArgument";
    case ErrorCode::FeatureDisabled:        return "FeatureDisabled";
    case ErrorCode::UnsupportedFormat:      return "UnsupportedFormat";
    case ErrorCode::FormatMismatch:         return "FormatMismatch";
    case ErrorCode::OutputNotEmpty:         return "OutputNotEmpty";
    case ErrorCode::PatchSha256Mismatch:    return "PatchSha256Mismatch";
    case ErrorCode::BaseTreeHashMismatch:   return "BaseTreeHashMismatch";
    case ErrorCode::TargetTreeHashMismatch: return "TargetTreeHashMismatch";
    case ErrorCode::CorruptedPatchFile:     return "CorruptedPatchFile";
    case ErrorCode::UnsafePath:             return "UnsafePath";
    case ErrorCode::SymlinkNotAllowed:      return "SymlinkNotAllowed";
    case ErrorCode::CaseConflictPath:       return "CaseConflictPath";
    case ErrorCode::ResourceLimitExceeded:  return "ResourceLimitExceeded";
    case ErrorCode::InsufficientDiskSpace:  return "InsufficientDiskSpace";
    case ErrorCode::OutOfMemory:            return "OutOfMemory";
    case ErrorCode::FileLocked:             return "FileLocked";
    case ErrorCode::IoError:                return "IoError";
    case ErrorCode::PatchApplyFailed:       return "PatchApplyFailed";
    case ErrorCode::DiffCreateFailed:       return "DiffCreateFailed";
    case ErrorCode::Cancelled:              return "Cancelled";
    }
    return "UnknownError";
}

std::string_view errorCategoryName(ErrorCategory category) noexcept
{
    switch (category)
    {
    case ErrorCategory::None:              return "None";
    case ErrorCategory::Usage:             return "Usage";
    case ErrorCategory::InputMismatch:     return "InputMismatch";
    case ErrorCategory::SecurityViolation: return "SecurityViolation";
    case ErrorCategory::ResourceOrIo:      return "ResourceOrIo";
    case ErrorCategory::Cancelled:         return "Cancelled";
    }
    return "Unknown";
}

ErrorCategory defaultCategoryFor(ErrorCode code) noexcept
{
    switch (code)
    {
    case ErrorCode::None:
        return ErrorCategory::None;

    case ErrorCode::InvalidArgument:
    case ErrorCode::FeatureDisabled:
    case ErrorCode::UnsupportedFormat:
    case ErrorCode::FormatMismatch:
    case ErrorCode::OutputNotEmpty:
        return ErrorCategory::Usage;

    case ErrorCode::PatchSha256Mismatch:
    case ErrorCode::BaseTreeHashMismatch:
    case ErrorCode::CorruptedPatchFile:
    case ErrorCode::PatchApplyFailed:
    case ErrorCode::DiffCreateFailed:
        return ErrorCategory::InputMismatch;

    case ErrorCode::UnsafePath:
    case ErrorCode::SymlinkNotAllowed:
    case ErrorCode::CaseConflictPath:
    case ErrorCode::ResourceLimitExceeded:
    case ErrorCode::TargetTreeHashMismatch:
        return ErrorCategory::SecurityViolation;

    case ErrorCode::InsufficientDiskSpace:
    case ErrorCode::OutOfMemory:
    case ErrorCode::FileLocked:
    case ErrorCode::IoError:
        return ErrorCategory::ResourceOrIo;

    case ErrorCode::Cancelled:
        return ErrorCategory::Cancelled;
    }
    return ErrorCategory::ResourceOrIo;
}

Error makeError(ErrorCode code, std::string message) noexcept
{
    return Error{
        .code     = code,
        .category = defaultCategoryFor(code),
        .message  = std::move(message),
    };
}

Error makeError(ErrorCode code, ErrorCategory category, std::string message) noexcept
{
    return Error{
        .code     = code,
        .category = category,
        .message  = std::move(message),
    };
}

} // namespace Hes::Delta
