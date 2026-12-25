#pragma once

#include <Hes/Delta/Core/Limits.h>
#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Global.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace Hes::Delta::Safety
{

struct SafeChildPath
{
    std::string           relativePosix; // Normalized POSIX relative path (original exact casing preserved)
    std::filesystem::path resolvedFull;  // Resolved path strictly confined inside rootDir
};

class HES_DELTA_API PathSanitizer
{
public:
    [[nodiscard]] static Result<SafeChildPath> resolveSafeChildPath(
        const std::filesystem::path& rootDir,
        std::string_view untrustedRelativePath,
        const Core::ResourceLimits& limits = {}) noexcept;

    [[nodiscard]] static bool isValidUtf8(std::string_view text) noexcept;
    [[nodiscard]] static std::string caseFoldAscii(std::string_view text) noexcept;
};

HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_PUSH

// Tracks normalized paths within a single tree/session to detect case-folding collisions
// and file/directory type conflicts (Docs/04 §2).
class HES_DELTA_API CaseConflictTracker
{
public:
    enum class EntryKind : std::uint8_t
    {
        File      = 0,
        Directory = 1,
    };

    CaseConflictTracker() noexcept;
    ~CaseConflictTracker() noexcept;
    CaseConflictTracker(CaseConflictTracker&& other) noexcept;
    CaseConflictTracker& operator=(CaseConflictTracker&& other) noexcept;
    CaseConflictTracker(const CaseConflictTracker&)            = delete;
    CaseConflictTracker& operator=(const CaseConflictTracker&) = delete;

    [[nodiscard]] Result<void> registerPath(std::string_view relativePosix, EntryKind kind) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_POP

} // namespace Hes::Delta::Safety
