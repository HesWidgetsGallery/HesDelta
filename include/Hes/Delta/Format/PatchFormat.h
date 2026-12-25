#pragma once

#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Global.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace Hes::Delta::Format
{

// Frozen patch format identifiers aligned with HesUpdater Manifest v2 deltas[].format (Docs/02 §2)
enum class PatchFormat : std::uint8_t
{
    HDiffDirZstd   = 1,
    HDiffDirRaw    = 2,
    HDiffFileZstd  = 3,
    HDiffFileRaw   = 4,
    HDiffDirLzma2  = 5,
    HDiffFileLzma2 = 6,
};

[[nodiscard]] HES_DELTA_API std::string_view    toString(PatchFormat format) noexcept;
[[nodiscard]] HES_DELTA_API Result<PatchFormat> parsePatchFormat(std::string_view text) noexcept;
[[nodiscard]] HES_DELTA_API bool                isDirectoryFormat(PatchFormat format) noexcept;
[[nodiscard]] HES_DELTA_API bool                usesZstd(PatchFormat format) noexcept;
[[nodiscard]] HES_DELTA_API bool                usesLzma2(PatchFormat format) noexcept;

struct PatchInfo
{
    PatchFormat   format{PatchFormat::HDiffDirZstd};
    bool          isDirectoryPatch{true};
    std::uint64_t patchFileSizeBytes{0};
    std::uint64_t expectedOldTotalBytes{0};
    std::uint64_t expectedNewTotalBytes{0};
    std::uint64_t newFileCount{0};
    std::uint64_t newDirCount{0};
    std::string   compressPluginName;
};

} // namespace Hes::Delta::Format
