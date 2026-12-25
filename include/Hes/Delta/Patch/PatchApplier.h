#pragma once

#include <Hes/Delta/Core/Limits.h>
#include <Hes/Delta/Core/Progress.h>
#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Format/PatchFormat.h>
#include <Hes/Delta/Global.h>

#include <Hes/Security/Hash/Digest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#if HES_DELTA_HAS_PATCH
namespace Hes::Delta::Patch
{

struct ApplyOptions
{
    std::optional<Format::PatchFormat>         expectedFormat;
    std::filesystem::path                      oldPath;         // STRICTLY READ-ONLY old dir or old file
    std::filesystem::path                      patchFilePath;   // .hdiff file path
    std::filesystem::path                      outputPath;      // Empty/non-existent target dir or new file
    std::optional<Hes::Security::Hash::Digest> expectedPatchSha256;
    std::optional<Hes::Security::Hash::Digest> expectedBaseTreeHash;
    std::optional<Hes::Security::Hash::Digest> expectedTargetTreeHash;
    std::vector<std::string>                   excludeRelativePrefixes;
    Core::ResourceLimits                       limits{};
    bool                                       cleanupOutputOnFailure{true};
    bool                                       overwriteOutputFile{false}; // Single-file mode only
};

struct ApplyStats
{
    Format::PatchFormat                         format{Format::PatchFormat::HDiffDirZstd};
    std::uint64_t                               bytesWritten{0};
    std::uint64_t                               filesWritten{0};
    std::optional<Hes::Security::Hash::Digest>  computedTargetTreeHash;
    std::chrono::milliseconds                   elapsed{};
};

class HES_DELTA_API PatchApplier
{
public:
    [[nodiscard]] static Result<ApplyStats> apply(
        const ApplyOptions& options,
        Core::ProgressCallback onProgress = {},
        std::stop_token stopToken = {}) noexcept;
};

} // namespace Hes::Delta::Patch
#endif
