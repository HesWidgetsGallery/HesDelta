#include <Hes/Delta/Format/PatchInspector.h>

#include "Internal/Stream/SafeFileStream.h"

#include <libHDiffPatch/HPatch/patch.h>
#if HES_DELTA_HAS_DIR_DIFF
    #include <dirDiffPatch/dir_patch/dir_patch.h>
#endif

#include <cstring>
#include <limits>

namespace Hes::Delta::Format
{
namespace
{

Result<PatchFormat> mapToPatchFormat(bool isDir, std::string_view compressType) noexcept
{
    if (compressType.empty())
    {
        return isDir ? PatchFormat::HDiffDirRaw : PatchFormat::HDiffFileRaw;
    }
    if (compressType == "zstd")
    {
        return isDir ? PatchFormat::HDiffDirZstd : PatchFormat::HDiffFileZstd;
    }
    if (compressType == "lzma2")
    {
        return isDir ? PatchFormat::HDiffDirLzma2 : PatchFormat::HDiffFileLzma2;
    }
    return std::unexpected(makeError(
        ErrorCode::UnsupportedFormat,
        "Unsupported HDiffPatch compression plugin: '" + std::string(compressType) + "'"));
}

Result<void> validateLimits(const PatchInfo& info, const Core::ResourceLimits& limits) noexcept
{
    if (info.patchFileSizeBytes > limits.maxPatchFileBytes)
    {
        return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch file exceeds maxPatchFileBytes"));
    }
    if (info.expectedNewTotalBytes > limits.maxOutputTotalBytes)
    {
        return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch expectedNewTotalBytes exceeds maxOutputTotalBytes"));
    }
    if (info.newFileCount > limits.maxFileCount)
    {
        return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch newFileCount exceeds maxFileCount"));
    }
    if (info.newDirCount > limits.maxDirCount)
    {
        return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch newDirCount exceeds maxDirCount"));
    }
    constexpr std::uint64_t kOneMiB = 1024ull * 1024ull;
    if (limits.maxExpansionRatio > 0 && info.patchFileSizeBytes >= kOneMiB)
    {
        // Bytes copied verbatim from oldData do not expand out of the patch payload itself;
        // enforce maxExpansionRatio against net output growth above expectedOldTotalBytes so
        // legitimate ~1 MiB binary deltas on large (e.g. 500 MiB) apps are never false-positived.
        const std::uint64_t netExpansionBytes =
            (info.expectedNewTotalBytes > info.expectedOldTotalBytes)
                ? (info.expectedNewTotalBytes - info.expectedOldTotalBytes)
                : 0u;
        const std::uint64_t ratio = netExpansionBytes / info.patchFileSizeBytes;
        if (ratio > limits.maxExpansionRatio)
        {
            return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch expansion ratio exceeds maxExpansionRatio bomb guard"));
        }
    }
    return {};
}

} // namespace

Result<PatchInfo> PatchInspector::inspectFile(
    const std::filesystem::path& patchFilePath,
    const Core::ResourceLimits& limits) noexcept
{
    try
    {
        if (patchFilePath.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "patchFilePath is empty"));
        }

        std::error_code ec;
        if (!std::filesystem::exists(patchFilePath, ec) || !std::filesystem::is_regular_file(patchFilePath, ec))
        {
            return std::unexpected(makeError(ErrorCode::IoError, "Patch file does not exist or is not a regular file"));
        }
        if (Internal::isSymlinkOrReparsePoint(patchFilePath))
        {
            return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Patch file cannot be a symlink or reparse point"));
        }

        const std::uint64_t fileSize = std::filesystem::file_size(patchFilePath, ec);
        if (ec)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "Failed to query patch file size: " + ec.message()));
        }
        if (fileSize == 0)
        {
            return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Patch file is empty"));
        }
        if (fileSize > limits.maxPatchFileBytes)
        {
            return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Patch file exceeds maxPatchFileBytes"));
        }

        Internal::ReadOnlyFileStream fileStream;
        if (auto r = fileStream.open(patchFilePath); !r)
        {
            return std::unexpected(r.error());
        }

        PatchInfo info{};
        info.patchFileSizeBytes = fileSize;

#if HES_DELTA_HAS_DIR_DIFF
        {
            TDirPatcher patcher{};
            TDirPatcher_init(&patcher);
            const TDirDiffInfo* dirInfo = nullptr;
            if (TDirPatcher_open(&patcher, fileStream.stream(), &dirInfo) &&
                dirInfo != nullptr && dirInfo->isDirDiff)
            {
                const std::string compType(dirInfo->hdiffInfo.compressType);
                auto fmt = mapToPatchFormat(true, compType);
                if (!fmt)
                {
                    TDirPatcher_close(&patcher);
                    return std::unexpected(fmt.error());
                }

                // Overflow-safe totals: oldRef + sameFileSize, newRef + sameFileSize
                const std::uint64_t oldRef  = dirInfo->hdiffInfo.oldDataSize;
                const std::uint64_t newRef  = dirInfo->hdiffInfo.newDataSize;
                const std::uint64_t sameSz  = patcher.dirDiffHead.sameFileSize;
                if (oldRef > std::numeric_limits<std::uint64_t>::max() - sameSz ||
                    newRef > std::numeric_limits<std::uint64_t>::max() - sameSz)
                {
                    TDirPatcher_close(&patcher);
                    return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Integer overflow in directory patch header totals"));
                }

                const std::uint64_t fileCnt = static_cast<std::uint64_t>(patcher.dirDiffHead.newRefFileCount) +
                                              static_cast<std::uint64_t>(patcher.dirDiffHead.sameFilePairCount);
                const std::uint64_t pathCnt = static_cast<std::uint64_t>(patcher.dirDiffHead.newPathCount);

                info.format                = *fmt;
                info.isDirectoryPatch      = true;
                info.expectedOldTotalBytes = oldRef + sameSz;
                info.expectedNewTotalBytes = newRef + sameSz;
                info.newFileCount          = fileCnt;
                info.newDirCount           = (pathCnt >= fileCnt) ? (pathCnt - fileCnt) : 0u;
                info.compressPluginName    = compType;

                TDirPatcher_close(&patcher);
                if (auto v = validateLimits(info, limits); !v)
                {
                    return std::unexpected(v.error());
                }
                return info;
            }
            TDirPatcher_close(&patcher);
        }
#endif

        // Single-file HDiffPatch detection (single-compressed HDIFFSF20 or standard HDIFF13)
        hpatch_singleCompressedDiffInfo sdiffInfo{};
        if (getSingleCompressedDiffInfo(&sdiffInfo, fileStream.stream(), 0))
        {
            const std::string compType(sdiffInfo.compressType);
            auto fmt = mapToPatchFormat(false, compType);
            if (!fmt) return std::unexpected(fmt.error());

            info.format                = *fmt;
            info.isDirectoryPatch      = false;
            info.expectedOldTotalBytes = sdiffInfo.oldDataSize;
            info.expectedNewTotalBytes = sdiffInfo.newDataSize;
            info.newFileCount          = 1;
            info.newDirCount           = 0;
            info.compressPluginName    = compType;

            if (auto v = validateLimits(info, limits); !v) return std::unexpected(v.error());
            return info;
        }

        hpatch_compressedDiffInfo hdiffInfo{};
        if (getCompressedDiffInfo(&hdiffInfo, fileStream.stream()))
        {
            const std::string compType(hdiffInfo.compressType);
            auto fmt = mapToPatchFormat(false, compType);
            if (!fmt) return std::unexpected(fmt.error());

            info.format                = *fmt;
            info.isDirectoryPatch      = false;
            info.expectedOldTotalBytes = hdiffInfo.oldDataSize;
            info.expectedNewTotalBytes = hdiffInfo.newDataSize;
            info.newFileCount          = 1;
            info.newDirCount           = 0;
            info.compressPluginName    = compType;

            if (auto v = validateLimits(info, limits); !v) return std::unexpected(v.error());
            return info;
        }

        return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Unrecognized or corrupted HDiffPatch header"));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory inspecting patch header"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, ex.what()));
    }
}

} // namespace Hes::Delta::Format
