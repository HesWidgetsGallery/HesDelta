#include <Hes/Delta/Patch/PatchApplier.h>

#if HES_DELTA_HAS_PATCH

#include <Hes/Delta/Format/PatchInspector.h>
#include <Hes/Delta/Safety/PathSanitizer.h>
#include <Hes/Delta/Safety/TreeHasher.h>

#include "Internal/Compression/Lzma2Plugin.h"
#include "Internal/Compression/ZstdPlugin.h"
#include "Internal/Stream/SafeFileStream.h"

#include <Hes/Security/Hash/Hash.h>

#include <file_for_patch.h>
#include <libHDiffPatch/HPatch/patch.h>
#if HES_DELTA_HAS_DIR_DIFF
    #include <dirDiffPatch/dir_patch/dir_patch.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace Hes::Delta::Patch
{
namespace
{

constexpr std::size_t kMinCacheBytes = 4u * 1024u * 1024u;
constexpr std::size_t kMaxCacheBytes = 512u * 1024u * 1024u;

std::size_t clampCacheBudget(std::size_t requested) noexcept
{
    return std::clamp(requested, kMinCacheBytes, kMaxCacheBytes);
}

[[nodiscard]] Result<Hes::Security::Hash::Algorithm> toModernHashAlgorithm(
    Hes::Security::Hash::AlgorithmId id) noexcept
{
    if (id.isLegacy)
    {
        return std::unexpected(makeError(
            ErrorCode::InvalidArgument,
            "Legacy hash algorithms are not supported for HesDelta verification"));
    }
    switch (static_cast<Hes::Security::Hash::Algorithm>(id.value))
    {
        case Hes::Security::Hash::Algorithm::SHA224:
        case Hes::Security::Hash::Algorithm::SHA256:
        case Hes::Security::Hash::Algorithm::SHA384:
        case Hes::Security::Hash::Algorithm::SHA512:
        case Hes::Security::Hash::Algorithm::SHA3_256:
        case Hes::Security::Hash::Algorithm::SHA3_512:
        case Hes::Security::Hash::Algorithm::BLAKE2b_512:
        case Hes::Security::Hash::Algorithm::BLAKE3:
            return static_cast<Hes::Security::Hash::Algorithm>(id.value);
        default:
            return std::unexpected(makeError(
                ErrorCode::InvalidArgument,
                "Unsupported hash algorithm in expected digest"));
    }
}

#if HES_DELTA_HAS_DIR_DIFF
struct SafeDirPatchContext
{
    std::filesystem::path             oldRoot;
    std::filesystem::path             newRoot;
    std::string                       oldRootUtf8Prefix;
    std::string                       newRootUtf8Prefix;
    Core::ResourceLimits              limits{};
    std::stop_token                   stopToken;
    Internal::GuardedStreamOutputProxy* outputProxy{nullptr};
    std::uint64_t                     filesWritten{0};
    std::uint64_t                     dirsCreated{0};
    std::uint64_t                     copiedBytes{0};
    ErrorCode                         errorCode{ErrorCode::None};
    std::string                       errorMessage;

    void setError(ErrorCode code, std::string msg)
    {
        if (errorCode == ErrorCode::None)
        {
            errorCode    = code;
            errorMessage = std::move(msg);
        }
    }

    // Strips root prefix from HDiffPatch callback path and runs PathSanitizer
    Result<std::string> extractAndSanitizeRelative(
        const char* fullUtf8,
        std::string_view rootPrefix,
        const std::filesystem::path& rootDir,
        bool allowRootEmpty,
        bool isDirectory)
    {
        if (fullUtf8 == nullptr)
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Null path passed to IDirPatchListener"));
        }
        std::string_view sv(fullUtf8);
        if (!sv.starts_with(rootPrefix))
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Path escaped target root prefix"));
        }
        sv.remove_prefix(rootPrefix.size());
        while (isDirectory && !sv.empty() && (sv.back() == '/' || sv.back() == '\\'))
        {
            sv.remove_suffix(1);
        }
        if (sv.empty())
        {
            if (allowRootEmpty) return std::string{};
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Empty relative file path"));
        }
        auto safe = Safety::PathSanitizer::resolveSafeChildPath(rootDir, sv, limits);
        if (!safe)
        {
            return std::unexpected(safe.error());
        }
        return std::move(safe->relativePosix);
    }
};

hpatch_BOOL listenerMakeNewDir(IDirPatchListener* listener, const char* newDir)
{
    auto* ctx = static_cast<SafeDirPatchContext*>(listener->listenerImport);
    if (ctx == nullptr) return hpatch_FALSE;
    if (ctx->stopToken.stop_requested())
    {
        ctx->setError(ErrorCode::Cancelled, "Directory patch cancelled");
        return hpatch_FALSE;
    }

    auto rel = ctx->extractAndSanitizeRelative(newDir, ctx->newRootUtf8Prefix, ctx->newRoot, true, true);
    if (!rel)
    {
        ctx->setError(rel.error().code, rel.error().message);
        return hpatch_FALSE;
    }
    if (!rel->empty())
    {
        ++ctx->dirsCreated;
        if (ctx->dirsCreated > ctx->limits.maxDirCount)
        {
            ctx->setError(ErrorCode::ResourceLimitExceeded, "Directory count exceeded maxDirCount");
            return hpatch_FALSE;
        }
    }

    std::error_code ec;
    const auto targetDir = rel->empty() ? ctx->newRoot : (ctx->newRoot / Internal::utf8ToPath(*rel));
    std::filesystem::create_directories(targetDir, ec);
    if (ec)
    {
        ctx->setError(ErrorCode::IoError, "Failed to create directory: " + ec.message());
        return hpatch_FALSE;
    }
    return hpatch_TRUE;
}

hpatch_BOOL listenerCopySameFile(
    IDirPatchListener* listener,
    const char* oldFileName,
    const char* newFileName,
    hpatch_ICopyDataListener* copyListener)
{
    auto* ctx = static_cast<SafeDirPatchContext*>(listener->listenerImport);
    if (ctx == nullptr) return hpatch_FALSE;
    if (ctx->stopToken.stop_requested())
    {
        ctx->setError(ErrorCode::Cancelled, "Directory patch cancelled");
        return hpatch_FALSE;
    }

    auto oldRel = ctx->extractAndSanitizeRelative(oldFileName, ctx->oldRootUtf8Prefix, ctx->oldRoot, false, false);
    if (!oldRel)
    {
        ctx->setError(oldRel.error().code, oldRel.error().message);
        return hpatch_FALSE;
    }
    auto newRel = ctx->extractAndSanitizeRelative(newFileName, ctx->newRootUtf8Prefix, ctx->newRoot, false, false);
    if (!newRel)
    {
        ctx->setError(newRel.error().code, newRel.error().message);
        return hpatch_FALSE;
    }

    const auto srcPath = ctx->oldRoot / Internal::utf8ToPath(*oldRel);
    const auto dstPath = ctx->newRoot / Internal::utf8ToPath(*newRel);

    Internal::ReadOnlyFileStream srcStream;
    if (auto r = srcStream.open(srcPath, ctx->stopToken); !r)
    {
        ctx->setError(r.error().code, r.error().message);
        return hpatch_FALSE;
    }
    const std::uint64_t fsize = srcStream.size();
    if (fsize > ctx->limits.maxSingleFileBytes)
    {
        ctx->setError(ErrorCode::ResourceLimitExceeded, "Copied file exceeds maxSingleFileBytes");
        return hpatch_FALSE;
    }
    if (ctx->copiedBytes + fsize > ctx->limits.maxOutputTotalBytes)
    {
        ctx->setError(ErrorCode::ResourceLimitExceeded, "Total copied bytes exceed maxOutputTotalBytes");
        return hpatch_FALSE;
    }

    Internal::GuardedOutputFileStream dstStream;
    if (auto r = dstStream.open(dstPath, fsize, fsize, {}, ctx->stopToken); !r)
    {
        ctx->setError(r.error().code, r.error().message);
        return hpatch_FALSE;
    }

    std::vector<unsigned char> buf(64u * 1024u);
    std::uint64_t pos = 0;
    while (pos < fsize)
    {
        if (ctx->stopToken.stop_requested())
        {
            ctx->setError(ErrorCode::Cancelled, "Directory patch cancelled during copySameFile");
            return hpatch_FALSE;
        }
        const std::size_t chunk = static_cast<std::size_t>(std::min<std::uint64_t>(fsize - pos, buf.size()));
        if (!srcStream.stream()->read(srcStream.stream(), pos, buf.data(), buf.data() + chunk))
        {
            ctx->setError(srcStream.wasCancelled() ? ErrorCode::Cancelled : ErrorCode::IoError, "Failed reading old file during copySameFile");
            return hpatch_FALSE;
        }
        if (!dstStream.stream()->write(dstStream.stream(), pos, buf.data(), buf.data() + chunk))
        {
            ctx->setError(dstStream.abortReason() != ErrorCode::None ? dstStream.abortReason() : ErrorCode::IoError,
                          "Failed writing new file during copySameFile");
            return hpatch_FALSE;
        }
        if (copyListener != nullptr && copyListener->copyedData != nullptr)
        {
            copyListener->copyedData(copyListener, buf.data(), buf.data() + chunk);
        }
        pos += chunk;
        ctx->copiedBytes += chunk;
        if (ctx->outputProxy != nullptr)
        {
            ctx->outputProxy->addExternalBytes(chunk, *newRel);
        }
    }

    if (auto cl = dstStream.close(); !cl)
    {
        ctx->setError(cl.error().code, cl.error().message);
        return hpatch_FALSE;
    }

    ++ctx->filesWritten;
    if (ctx->filesWritten > ctx->limits.maxFileCount)
    {
        ctx->setError(ErrorCode::ResourceLimitExceeded, "Written file count exceeded maxFileCount");
        return hpatch_FALSE;
    }
    if (ctx->outputProxy != nullptr)
    {
        ctx->outputProxy->incrementFiles(*newRel);
    }
    return hpatch_TRUE;
}

hpatch_BOOL listenerOpenNewFile(
    IDirPatchListener* listener,
    hpatch_TFileStreamOutput* out_curNewFile,
    const char* newFileName,
    hpatch_StreamPos_t newFileSize)
{
    auto* ctx = static_cast<SafeDirPatchContext*>(listener->listenerImport);
    if (ctx == nullptr) return hpatch_FALSE;
    if (ctx->stopToken.stop_requested())
    {
        ctx->setError(ErrorCode::Cancelled, "Directory patch cancelled");
        return hpatch_FALSE;
    }

    auto rel = ctx->extractAndSanitizeRelative(newFileName, ctx->newRootUtf8Prefix, ctx->newRoot, false, false);
    if (!rel)
    {
        ctx->setError(rel.error().code, rel.error().message);
        return hpatch_FALSE;
    }
    if (newFileSize > ctx->limits.maxSingleFileBytes)
    {
        ctx->setError(ErrorCode::ResourceLimitExceeded, "Patched file exceeds maxSingleFileBytes");
        return hpatch_FALSE;
    }

    std::error_code ec;
    const auto dstPath = ctx->newRoot / Internal::utf8ToPath(*rel);
    if (!dstPath.parent_path().empty())
    {
        std::filesystem::create_directories(dstPath.parent_path(), ec);
        if (ec)
        {
            ctx->setError(ErrorCode::IoError, "Failed to create parent directory: " + ec.message());
            return hpatch_FALSE;
        }
    }

    const std::string dstUtf8 = Internal::pathToUtf8(dstPath);
    if (!hpatch_TFileStreamOutput_open(out_curNewFile, dstUtf8.c_str(), newFileSize))
    {
        ctx->setError(ErrorCode::IoError, "Failed to open output file for writing: " + *rel);
        return hpatch_FALSE;
    }

    ++ctx->filesWritten;
    if (ctx->filesWritten > ctx->limits.maxFileCount)
    {
        (void)hpatch_TFileStreamOutput_close(out_curNewFile);
        ctx->setError(ErrorCode::ResourceLimitExceeded, "Written file count exceeded maxFileCount");
        return hpatch_FALSE;
    }
    if (ctx->outputProxy != nullptr)
    {
        ctx->outputProxy->incrementFiles(*rel);
    }
    return hpatch_TRUE;
}

hpatch_BOOL listenerCloseNewFile(
    IDirPatchListener* listener,
    hpatch_TFileStreamOutput* curNewFile)
{
    auto* ctx = static_cast<SafeDirPatchContext*>(listener->listenerImport);
    const hpatch_BOOL ok = hpatch_TFileStreamOutput_close(curNewFile);
    if (!ok && ctx != nullptr)
    {
        ctx->setError(ErrorCode::IoError, "Failed to close patched output file");
    }
    return ok;
}

// Pre-validates 100% of old & new relative paths loaded from the HDiffPatch directory header
// BEFORE opening any OS handles or creating any output files!
Result<void> prevalidateDirPatchPaths(
    const TDirPatcher& patcher,
    const std::filesystem::path& oldRoot,
    const std::filesystem::path& newRoot,
    const Core::ResourceLimits& limits)
{
    Safety::CaseConflictTracker newCaseTracker;
    for (std::size_t i = 0; i < patcher.dirDiffHead.newPathCount; ++i)
    {
        const char* raw = patcher._newDir.newUtf8PathList[i];
        if (raw == nullptr)
        {
            return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Null entry in newUtf8PathList"));
        }
        std::string_view sv(raw);
        const bool isDir = !sv.empty() && (sv.back() == '/' || sv.back() == '\\');
        while (!sv.empty() && (sv.back() == '/' || sv.back() == '\\')) sv.remove_suffix(1);
        if (sv.empty()) continue; // root directory entry

        auto safe = Safety::PathSanitizer::resolveSafeChildPath(newRoot, sv, limits);
        if (!safe) return std::unexpected(safe.error());
        const auto kind = isDir ? Safety::CaseConflictTracker::EntryKind::Directory
                                : Safety::CaseConflictTracker::EntryKind::File;
        if (auto cc = newCaseTracker.registerPath(safe->relativePosix, kind); !cc)
        {
            return std::unexpected(cc.error());
        }
    }

    for (std::size_t i = 0; i < patcher.dirDiffHead.oldPathCount; ++i)
    {
        const char* raw = patcher.oldUtf8PathList[i];
        if (raw == nullptr)
        {
            return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Null entry in oldUtf8PathList"));
        }
        std::string_view sv(raw);
        while (!sv.empty() && (sv.back() == '/' || sv.back() == '\\')) sv.remove_suffix(1);
        if (sv.empty()) continue;

        auto safe = Safety::PathSanitizer::resolveSafeChildPath(oldRoot, sv, limits);
        if (!safe) return std::unexpected(safe.error());
        if (Internal::isSymlinkOrReparsePoint(safe->resolvedFull))
        {
            return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Symlink/reparse point in old directory rejected"));
        }
    }

    // Validate individual newRefSizeList against maxSingleFileBytes
    for (std::size_t i = 0; i < patcher.dirDiffHead.newRefFileCount; ++i)
    {
        if (patcher._newDir.newRefSizeList[i] > limits.maxSingleFileBytes)
        {
            return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Directory patch file size exceeds maxSingleFileBytes"));
        }
    }
    return {};
}
#endif // HES_DELTA_HAS_DIR_DIFF

} // namespace

Result<ApplyStats> PatchApplier::apply(
    const ApplyOptions& options,
    Core::ProgressCallback onProgress,
    std::stop_token stopToken) noexcept
{
    try
    {
        const auto startTime = std::chrono::steady_clock::now();

        if (options.oldPath.empty() || options.patchFilePath.empty() || options.outputPath.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "ApplyOptions requires oldPath, patchFilePath, and outputPath"));
        }
        if (stopToken.stop_requested())
        {
            return std::unexpected(makeError(ErrorCode::Cancelled, "Patch apply cancelled before start"));
        }

        // 1. Pre-open anti-TOCTOU patch SHA-256 verification
        if (options.expectedPatchSha256.has_value())
        {
            auto actualPatchSha = Hes::Security::Hash::computeFile(
                Hes::Security::Hash::Algorithm::SHA256,
                options.patchFilePath);
            if (!actualPatchSha)
            {
                return std::unexpected(makeError(ErrorCode::IoError, std::string(actualPatchSha.error().message())));
            }
            if (!(*actualPatchSha == *options.expectedPatchSha256))
            {
                return std::unexpected(makeError(ErrorCode::PatchSha256Mismatch, "Patch file SHA-256 mismatch"));
            }
        }

        // 2. Zero-extraction header inspection + format & ResourceLimits preflight
        auto infoRes = Format::PatchInspector::inspectFile(options.patchFilePath, options.limits);
        if (!infoRes)
        {
            return std::unexpected(infoRes.error());
        }
        const auto& info = *infoRes;

        if (options.expectedFormat.has_value() && info.format != *options.expectedFormat)
        {
            return std::unexpected(makeError(
                ErrorCode::FormatMismatch,
                "Patch format mismatch: expected '" + std::string(Format::toString(*options.expectedFormat)) +
                "', actual '" + std::string(Format::toString(info.format)) + "'"));
        }

        if (Format::usesZstd(info.format))
        {
#if !HES_DELTA_HAS_ZSTD
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "Zstd support is disabled in this HesDelta build"));
#endif
        }
        else if (Format::usesLzma2(info.format))
        {
#if !HES_DELTA_HAS_LZMA2
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "LZMA2 support is disabled in this HesDelta build"));
#endif
        }

        // 3. Disk space pre-check (expectedNewTotalBytes + 10% headroom)
        if (info.expectedNewTotalBytes > 0)
        {
            if (auto avail = Internal::availableDiskSpaceBytes(options.outputPath); avail.has_value())
            {
                const std::uint64_t needed = info.expectedNewTotalBytes + (info.expectedNewTotalBytes / 10u);
                if (*avail < needed)
                {
                    return std::unexpected(makeError(ErrorCode::InsufficientDiskSpace, "Insufficient disk space for patch output"));
                }
            }
        }

        const std::size_t cacheBudget = clampCacheBudget(options.limits.maxCacheMemoryBytes);

        // Prepare per-session decompress plugin
#if HES_DELTA_HAS_ZSTD
        Internal::ZstdDecompressPlugin zstdPlugin;
#endif
#if HES_DELTA_HAS_LZMA2
        Internal::Lzma2DecompressPlugin lzma2Plugin(cacheBudget);
#endif
        hpatch_TDecompress* decompressPlugin = nullptr;
        if (Format::usesZstd(info.format))
        {
#if HES_DELTA_HAS_ZSTD
            decompressPlugin = &zstdPlugin.plugin;
#endif
        }
        else if (Format::usesLzma2(info.format))
        {
#if HES_DELTA_HAS_LZMA2
            decompressPlugin = &lzma2Plugin.plugin;
#endif
        }

        // =====================================================================
        // Directory Patch Path (hdiff-dir-zstd / hdiff-dir-raw)
        // =====================================================================
        if (info.isDirectoryPatch)
        {
#if !HES_DELTA_HAS_DIR_DIFF
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "Directory patch support is disabled in this HesDelta build"));
#else
            std::error_code ec;
            if (!std::filesystem::is_directory(options.oldPath, ec) || ec)
            {
                return std::unexpected(makeError(ErrorCode::InvalidArgument, "oldPath must be an existing directory for directory patch"));
            }
            if (Internal::isSymlinkOrReparsePoint(options.oldPath))
            {
                return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "oldPath cannot be a symlink or reparse point"));
            }

            // Output directory MUST NOT exist or MUST be empty (never in-place!)
            if (std::filesystem::exists(options.outputPath, ec))
            {
                if (!std::filesystem::is_directory(options.outputPath, ec) ||
                    !std::filesystem::is_empty(options.outputPath, ec))
                {
                    return std::unexpected(makeError(ErrorCode::OutputNotEmpty, "outputPath must not exist or must be an empty directory"));
                }
            }

            // Pre-verify oldPath TreeHash-v1 if requested
            if (options.expectedBaseTreeHash.has_value())
            {
                auto baseAlgo = toModernHashAlgorithm(options.expectedBaseTreeHash->algorithm());
                if (!baseAlgo) return std::unexpected(baseAlgo.error());
                Safety::TreeHashOptions thOpts{};
                thOpts.algorithm               = *baseAlgo;
                thOpts.excludeRelativePrefixes = options.excludeRelativePrefixes;
                auto actualBase = Safety::TreeHasher::compute(options.oldPath, thOpts, stopToken);
                if (!actualBase) return std::unexpected(actualBase.error());
                if (!(*actualBase == *options.expectedBaseTreeHash))
                {
                    return std::unexpected(makeError(ErrorCode::BaseTreeHashMismatch, "oldPath TreeHash-v1 does not match expectedBaseTreeHash"));
                }
            }

            auto cleanupOutput = [&]() {
                if (options.cleanupOutputOnFailure)
                {
                    std::error_code rmEc;
                    std::filesystem::remove_all(options.outputPath, rmEc);
                }
            };

            Internal::ReadOnlyFileStream patchStream;
            if (auto r = patchStream.open(options.patchFilePath, stopToken); !r)
            {
                return std::unexpected(r.error());
            }

            TDirPatcher patcher{};
            TDirPatcher_init(&patcher);
            struct DirPatcherGuard
            {
                TDirPatcher* p;
                bool         oldRefOpened{false};
                bool         newDirOpened{false};
                ~DirPatcherGuard()
                {
                    if (newDirOpened) (void)TDirPatcher_closeNewDirStream(p);
                    if (oldRefOpened) (void)TDirPatcher_closeOldRefStream(p);
                    (void)TDirPatcher_close(p);
                }
            } guard{&patcher};

            const TDirDiffInfo* dirDiffInfo = nullptr;
            if (!TDirPatcher_open(&patcher, patchStream.stream(), &dirDiffInfo) || dirDiffInfo == nullptr)
            {
                return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Failed to open HDiffPatch directory patch"));
            }

            std::string oldRootUtf8 = Internal::pathToUtf8(options.oldPath);
            std::string newRootUtf8 = Internal::pathToUtf8(options.outputPath);
#ifdef _WIN32
            for (char& c : oldRootUtf8) { if (c == '/') c = '\\'; }
            for (char& c : newRootUtf8) { if (c == '/') c = '\\'; }
#endif
            if (!oldRootUtf8.empty() && oldRootUtf8.back() != kPatch_dirSeparator) oldRootUtf8.push_back(kPatch_dirSeparator);
            if (!newRootUtf8.empty() && newRootUtf8.back() != kPatch_dirSeparator) newRootUtf8.push_back(kPatch_dirSeparator);

            if (!TDirPatcher_loadDirData(&patcher, decompressPlugin, oldRootUtf8.c_str(), newRootUtf8.c_str()))
            {
                return std::unexpected(makeError(ErrorCode::CorruptedPatchFile, "Failed to load HDiffPatch directory metadata"));
            }

            // Pre-validate 100% of paths BEFORE touching filesystem!
            if (auto pv = prevalidateDirPatchPaths(patcher, options.oldPath, options.outputPath, options.limits); !pv)
            {
                return std::unexpected(pv.error());
            }

            std::filesystem::create_directories(options.outputPath, ec);
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to create outputPath: " + ec.message()));
            }

            const std::size_t maxHandles = std::clamp<std::size_t>(
                options.limits.maxOpenFileHandles,
                kMaxOpenFileNumber_limit_min + 3u,
                128u);

            const hpatch_TStreamInput* oldRefStream = nullptr;
            if (!TDirPatcher_openOldRefAsStream(&patcher, maxHandles, &oldRefStream))
            {
                cleanupOutput();
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to open read-only old reference stream"));
            }
            guard.oldRefOpened = true;

            SafeDirPatchContext listenerCtx{};
            listenerCtx.oldRoot           = options.oldPath;
            listenerCtx.newRoot           = options.outputPath;
            listenerCtx.oldRootUtf8Prefix = oldRootUtf8;
            listenerCtx.newRootUtf8Prefix = newRootUtf8;
            listenerCtx.limits            = options.limits;
            listenerCtx.stopToken         = stopToken;

            IDirPatchListener dirListener{};
            dirListener.listenerImport = &listenerCtx;
            dirListener.makeNewDir     = &listenerMakeNewDir;
            dirListener.copySameFile   = &listenerCopySameFile;
            dirListener.openNewFile    = &listenerOpenNewFile;
            dirListener.closeNewFile   = &listenerCloseNewFile;

            const hpatch_TStreamOutput* rawNewDirStream = nullptr;
            if (!TDirPatcher_openNewDirAsStream(&patcher, &dirListener, &rawNewDirStream))
            {
                guard.newDirOpened = true;
                (void)TDirPatcher_closeNewDirStream(&patcher);
                guard.newDirOpened = false;
                (void)TDirPatcher_closeOldRefStream(&patcher);
                guard.oldRefOpened = false;
                cleanupOutput();
                if (listenerCtx.errorCode != ErrorCode::None)
                {
                    return std::unexpected(makeError(listenerCtx.errorCode, listenerCtx.errorMessage));
                }
                return std::unexpected(makeError(ErrorCode::PatchApplyFailed, "Failed to open new directory output stream"));
            }
            guard.newDirOpened = true;

            Internal::GuardedStreamOutputProxy outputProxy(
                rawNewDirStream,
                options.limits.maxOutputTotalBytes,
                info.expectedNewTotalBytes,
                info.newFileCount,
                onProgress,
                stopToken);
            listenerCtx.outputProxy = &outputProxy;

            // Allocate bounded streaming cache buffer (never exceeds maxCacheMemoryBytes!)
            const std::size_t actualCache = std::min<std::size_t>(
                cacheBudget,
                std::max<std::size_t>(256u * 1024u, static_cast<std::size_t>(
                    std::min<std::uint64_t>(info.expectedOldTotalBytes + 256u * 1024u, cacheBudget))));
            std::vector<unsigned char> tempCache(actualCache);

            const hpatch_BOOL ok = TDirPatcher_patch(
                &patcher,
                outputProxy.stream(),
                oldRefStream,
                tempCache.data(),
                tempCache.data() + tempCache.size(),
                1);

            // Close all OS file handles BEFORE post-hash or failure cleanup!
            const hpatch_BOOL closedNew = TDirPatcher_closeNewDirStream(&patcher);
            guard.newDirOpened = false;
            const hpatch_BOOL closedOld = TDirPatcher_closeOldRefStream(&patcher);
            guard.oldRefOpened = false;

            if (!ok || !closedNew || !closedOld)
            {
                cleanupOutput();
                if (stopToken.stop_requested() || patchStream.wasCancelled() ||
                    outputProxy.abortReason() == ErrorCode::Cancelled ||
                    listenerCtx.errorCode == ErrorCode::Cancelled)
                {
                    return std::unexpected(makeError(ErrorCode::Cancelled, "Directory patch apply cancelled"));
                }
                if (listenerCtx.errorCode != ErrorCode::None)
                {
                    return std::unexpected(makeError(listenerCtx.errorCode, listenerCtx.errorMessage));
                }
                if (outputProxy.abortReason() != ErrorCode::None)
                {
                    return std::unexpected(makeError(outputProxy.abortReason(), "Directory patch aborted by stream guard"));
                }
                return std::unexpected(makeError(ErrorCode::PatchApplyFailed, "HDiffPatch TDirPatcher_patch failed"));
            }

            // Compute & verify TreeHash-v1 of materialized output directory
            Hes::Security::Hash::Algorithm targetAlgo = Hes::Security::Hash::Algorithm::SHA256;
            if (options.expectedTargetTreeHash.has_value())
            {
                auto parsedAlgo = toModernHashAlgorithm(options.expectedTargetTreeHash->algorithm());
                if (!parsedAlgo)
                {
                    cleanupOutput();
                    return std::unexpected(parsedAlgo.error());
                }
                targetAlgo = *parsedAlgo;
            }
            Safety::TreeHashOptions thOpts{};
            thOpts.algorithm               = targetAlgo;
            thOpts.excludeRelativePrefixes = options.excludeRelativePrefixes;
            auto computedTree = Safety::TreeHasher::compute(options.outputPath, thOpts, stopToken);
            if (!computedTree)
            {
                cleanupOutput();
                return std::unexpected(computedTree.error());
            }
            if (options.expectedTargetTreeHash.has_value() && !(*computedTree == *options.expectedTargetTreeHash))
            {
                cleanupOutput();
                return std::unexpected(makeError(
                    ErrorCode::TargetTreeHashMismatch,
                    "Post-patch output directory TreeHash-v1 does not match expectedTargetTreeHash"));
            }

            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startTime);
            return ApplyStats{
                .format                 = info.format,
                .bytesWritten           = outputProxy.bytesWritten(),
                .filesWritten           = listenerCtx.filesWritten,
                .computedTargetTreeHash = std::move(*computedTree),
                .elapsed                = elapsed,
            };
#endif
        }

        // =====================================================================
        // Single-File Patch Path (hdiff-file-zstd / hdiff-file-raw)
        // =====================================================================
        std::error_code ec;
        if (!std::filesystem::is_regular_file(options.oldPath, ec) || ec)
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "oldPath must be an existing regular file for single-file patch"));
        }
        if (std::filesystem::exists(options.outputPath, ec) && !options.overwriteOutputFile)
        {
            return std::unexpected(makeError(ErrorCode::OutputNotEmpty, "outputPath already exists and overwriteOutputFile is false"));
        }

        if (options.expectedBaseTreeHash.has_value())
        {
            auto baseAlgo = toModernHashAlgorithm(options.expectedBaseTreeHash->algorithm());
            if (!baseAlgo) return std::unexpected(baseAlgo.error());
            auto actualBase = Hes::Security::Hash::computeFile(*baseAlgo, options.oldPath);
            if (!actualBase) return std::unexpected(makeError(ErrorCode::IoError, std::string(actualBase.error().message())));
            if (!(*actualBase == *options.expectedBaseTreeHash))
            {
                return std::unexpected(makeError(ErrorCode::BaseTreeHashMismatch, "oldPath file hash does not match expectedBaseTreeHash"));
            }
        }

        auto cleanupFile = [&]() {
            if (options.cleanupOutputOnFailure)
            {
                std::error_code rmEc;
                std::filesystem::remove(options.outputPath, rmEc);
            }
        };

        Internal::ReadOnlyFileStream oldStream;
        if (auto r = oldStream.open(options.oldPath, stopToken); !r) return std::unexpected(r.error());

        Internal::ReadOnlyFileStream patchStream;
        if (auto r = patchStream.open(options.patchFilePath, stopToken); !r) return std::unexpected(r.error());

        if (info.expectedNewTotalBytes > options.limits.maxSingleFileBytes)
        {
            return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Single-file patch output exceeds maxSingleFileBytes"));
        }

        Internal::GuardedOutputFileStream outStream;
        if (auto r = outStream.open(
                options.outputPath,
                info.expectedNewTotalBytes,
                info.expectedNewTotalBytes,
                onProgress,
                stopToken);
            !r)
        {
            return std::unexpected(r.error());
        }

        hpatch_BOOL ok = hpatch_FALSE;
        hpatch_singleCompressedDiffInfo sdiffInfo{};
        if (getSingleCompressedDiffInfo(&sdiffInfo, patchStream.stream(), 0))
        {
            const std::size_t stepMem = static_cast<std::size_t>(sdiffInfo.stepMemSize);
            if (stepMem > cacheBudget)
            {
                (void)outStream.close();
                cleanupFile();
                return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Single-stream patch stepMemSize exceeds maxCacheMemoryBytes"));
            }
            const std::size_t ioExtra = std::min<std::size_t>(cacheBudget - stepMem, 1024u * 1024u);
            std::vector<unsigned char> cacheBuf(stepMem + std::max<std::size_t>(ioExtra, hpatch_kStreamCacheSize * 4u));
            ok = patch_single_compressed_diff(
                outStream.stream(),
                oldStream.stream(),
                patchStream.stream(),
                sdiffInfo.diffDataPos,
                sdiffInfo.uncompressedSize,
                sdiffInfo.compressedSize,
                decompressPlugin,
                sdiffInfo.coverCount,
                stepMem,
                cacheBuf.data(),
                cacheBuf.data() + cacheBuf.size(),
                nullptr,
                1);
        }
        else
        {
            std::vector<unsigned char> cacheBuf(std::min<std::size_t>(cacheBudget, 4u * 1024u * 1024u));
            ok = patch_decompress_with_cache(
                outStream.stream(),
                oldStream.stream(),
                patchStream.stream(),
                decompressPlugin,
                cacheBuf.data(),
                cacheBuf.data() + cacheBuf.size());
        }

        auto closeRes = outStream.close();
        if (!ok || !closeRes)
        {
            cleanupFile();
            if (stopToken.stop_requested() || oldStream.wasCancelled() || patchStream.wasCancelled() ||
                outStream.abortReason() == ErrorCode::Cancelled)
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "Single-file patch apply cancelled"));
            }
            if (outStream.abortReason() != ErrorCode::None)
            {
                return std::unexpected(makeError(outStream.abortReason(), "Single-file patch aborted by output guard"));
            }
            return std::unexpected(makeError(ErrorCode::PatchApplyFailed, "HDiffPatch single-file apply failed"));
        }

        Hes::Security::Hash::Algorithm hashAlgo = Hes::Security::Hash::Algorithm::SHA256;
        if (options.expectedTargetTreeHash.has_value())
        {
            auto parsedAlgo = toModernHashAlgorithm(options.expectedTargetTreeHash->algorithm());
            if (!parsedAlgo)
            {
                cleanupFile();
                return std::unexpected(parsedAlgo.error());
            }
            hashAlgo = *parsedAlgo;
        }
        auto actualTargetHash = Hes::Security::Hash::computeFile(hashAlgo, options.outputPath);
        if (!actualTargetHash)
        {
            cleanupFile();
            return std::unexpected(makeError(ErrorCode::IoError, std::string(actualTargetHash.error().message())));
        }
        if (options.expectedTargetTreeHash.has_value() && !(*actualTargetHash == *options.expectedTargetTreeHash))
        {
            cleanupFile();
            return std::unexpected(makeError(ErrorCode::TargetTreeHashMismatch, "Single-file output hash does not match expectedTargetTreeHash"));
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTime);
        return ApplyStats{
            .format                 = info.format,
            .bytesWritten           = outStream.bytesWritten(),
            .filesWritten           = 1,
            .computedTargetTreeHash = std::move(*actualTargetHash),
            .elapsed                = elapsed,
        };
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory in PatchApplier::apply"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::PatchApplyFailed, ex.what()));
    }
}

} // namespace Hes::Delta::Patch
#endif
