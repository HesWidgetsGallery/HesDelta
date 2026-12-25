#pragma once

#include <Hes/Delta/Core/Limits.h>
#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Format/PatchFormat.h>
#include <Hes/Delta/Global.h>

#include <filesystem>

namespace Hes::Delta::Format
{

// Zero-extraction patch header inspector (Docs/02 §3): reads ONLY patch metadata without
// writing to disk or decompressing bulk patch streams, enforcing ResourceLimits upfront.
class HES_DELTA_API PatchInspector
{
public:
    [[nodiscard]] static Result<PatchInfo> inspectFile(
        const std::filesystem::path& patchFilePath,
        const Core::ResourceLimits& limits = {}) noexcept;
};

} // namespace Hes::Delta::Format
