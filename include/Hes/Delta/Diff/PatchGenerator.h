#pragma once

#include <Hes/Delta/Core/Progress.h>
#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Format/PatchFormat.h>
#include <Hes/Delta/Global.h>

#include <Hes/Security/Hash/Digest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

#if HES_DELTA_HAS_DIFF
namespace Hes::Delta::Diff
{

struct CreateOptions
{
    Format::PatchFormat      format{Format::PatchFormat::HDiffDirZstd};
    std::filesystem::path    oldPath;
    std::filesystem::path    newPath;
    std::filesystem::path    outputPatchFilePath;
    std::vector<std::string> excludeRelativePrefixes;
    int                      compressionLevel{10};    // Zstd level 1..19 (default 10)
    int                      minSingleMatchScore{6};  // HDiffPatch match score (default 6)
    std::size_t              threadCount{0};          // 0 = auto min(8, hardware_concurrency)
    bool                     useStreamDiff{false};    // true = bounded memory stream diff for huge payloads
    bool                     overwriteOutput{true};
};

struct CreateResult
{
    Format::PatchFormat         format{Format::PatchFormat::HDiffDirZstd};
    std::filesystem::path       patchFilePath;
    std::uint64_t               patchSizeBytes{0};
    Hes::Security::Hash::Digest patchSha256;
    Hes::Security::Hash::Digest baseTreeHash;
    Hes::Security::Hash::Digest targetTreeHash;
    std::uint64_t               oldTotalBytes{0};
    std::uint64_t               newTotalBytes{0};
    std::chrono::milliseconds   elapsed{};
};

class HES_DELTA_API PatchGenerator
{
public:
    [[nodiscard]] static Result<CreateResult> create(
        const CreateOptions& options,
        Core::ProgressCallback onProgress = {},
        std::stop_token stopToken = {}) noexcept;
};

} // namespace Hes::Delta::Diff
#endif
