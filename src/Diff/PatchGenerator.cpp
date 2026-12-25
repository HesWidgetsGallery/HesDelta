#include <Hes/Delta/Diff/PatchGenerator.h>

#if HES_DELTA_HAS_DIFF

#include <Hes/Delta/Safety/PathSanitizer.h>
#include <Hes/Delta/Safety/TreeHasher.h>

#include "Internal/Compression/Lzma2Plugin.h"
#include "Internal/Compression/ZstdPlugin.h"
#include "Internal/Stream/SafeFileStream.h"

#include <Hes/Security/Hash/Hash.h>

#ifdef _MSC_VER
    #pragma warning(push)
    #pragma warning(disable: 4100)
#endif
#include <file_for_patch.h>
#include <libHDiffPatch/HDiff/diff.h>
#if HES_DELTA_HAS_DIR_DIFF
    #include <dirDiffPatch/dir_diff/dir_diff.h>
#endif
#ifdef _MSC_VER
    #pragma warning(pop)
#endif

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

namespace Hes::Delta::Diff
{
namespace
{

bool isExcludedPrefix(std::string_view relPosix, const std::vector<std::string>& prefixes) noexcept
{
    for (const auto& pref : prefixes)
    {
        if (pref.empty()) continue;
        std::string_view p = pref;
        while (!p.empty() && p.back() == '/') p.remove_suffix(1);
        if (p.empty()) continue;
        if (relPosix == p) return true;
        if (relPosix.size() > p.size() && relPosix.starts_with(p) && relPosix[p.size()] == '/')
        {
            return true;
        }
    }
    return false;
}

#if HES_DELTA_HAS_DIR_DIFF
// Safely builds HDiffPatch TManifest while rejecting symlinks, unsafe paths, and case conflicts
// and honoring excludeRelativePrefixes.
Result<std::pair<TManifest, std::uint64_t>> buildSafeDirManifest(
    const std::filesystem::path& rootDir,
    const std::vector<std::string>& excludePrefixes,
    std::stop_token stopToken)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(rootDir, ec) || ec)
    {
        return std::unexpected(makeError(ErrorCode::InvalidArgument, "Directory does not exist: " + Internal::pathToUtf8(rootDir)));
    }
    if (Internal::isSymlinkOrReparsePoint(rootDir))
    {
        return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Root directory cannot be a symlink/reparse point"));
    }

    std::string rootUtf8 = Internal::pathToUtf8(rootDir);
#ifdef _WIN32
    for (char& c : rootUtf8) { if (c == '/') c = '\\'; }
#endif
    assignDirTag(rootUtf8);

    TManifest manifest{};
    manifest.rootPath = rootUtf8;
    manifest.pathList.push_back(rootUtf8);

    Safety::CaseConflictTracker caseTracker;
    std::uint64_t               totalBytes = 0;

    std::filesystem::recursive_directory_iterator it(rootDir, std::filesystem::directory_options::none, ec);
    if (ec)
    {
        return std::unexpected(makeError(ErrorCode::IoError, "Failed to iterate directory: " + ec.message()));
    }

    for (; it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    {
        if (ec) return std::unexpected(makeError(ErrorCode::IoError, ec.message()));
        if (stopToken.stop_requested()) return std::unexpected(makeError(ErrorCode::Cancelled, "Diff generation cancelled"));

        const auto& p  = it->path();
        const auto  st = it->symlink_status(ec);
        if (ec) return std::unexpected(makeError(ErrorCode::IoError, ec.message()));
        if (std::filesystem::is_symlink(st) || Internal::isSymlinkOrReparsePoint(p))
        {
            return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Symlink/reparse point rejected during diff generation"));
        }

        const auto relPath = std::filesystem::relative(p, rootDir, ec);
        if (ec) return std::unexpected(makeError(ErrorCode::IoError, ec.message()));
        const auto u8 = relPath.generic_u8string();
        const std::string relStr(reinterpret_cast<const char*>(u8.data()), u8.size());

        if (isExcludedPrefix(relStr, excludePrefixes))
        {
            if (std::filesystem::is_directory(st)) it.disable_recursion_pending();
            continue;
        }

        auto safe = Safety::PathSanitizer::resolveSafeChildPath(rootDir, relStr);
        if (!safe) return std::unexpected(safe.error());

        std::string fullPathUtf8 = rootUtf8 + safe->relativePosix;
#ifdef _WIN32
        for (std::size_t k = rootUtf8.size(); k < fullPathUtf8.size(); ++k)
        {
            if (fullPathUtf8[k] == '/') fullPathUtf8[k] = '\\';
        }
#endif

        if (std::filesystem::is_directory(st))
        {
            if (auto cc = caseTracker.registerPath(safe->relativePosix, Safety::CaseConflictTracker::EntryKind::Directory); !cc)
            {
                return std::unexpected(cc.error());
            }
            assignDirTag(fullPathUtf8);
            manifest.pathList.push_back(std::move(fullPathUtf8));
        }
        else if (std::filesystem::is_regular_file(st))
        {
            if (auto cc = caseTracker.registerPath(safe->relativePosix, Safety::CaseConflictTracker::EntryKind::File); !cc)
            {
                return std::unexpected(cc.error());
            }
            totalBytes += std::filesystem::file_size(p, ec);
            manifest.pathList.push_back(std::move(fullPathUtf8));
        }
        else
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Unsupported special filesystem entry during diff"));
        }
    }

    sortDirPathList(manifest.pathList);
    return std::pair{std::move(manifest), totalBytes};
}

class SimpleDirDiffListener final : public IDirDiffListener
{
public:
    bool isExecuteFile(const std::string& fileName) override
    {
        return hpatch_getIsExecuteFile(fileName.c_str()) != hpatch_FALSE;
    }
};
#endif

} // namespace

Result<CreateResult> PatchGenerator::create(
    const CreateOptions& options,
    Core::ProgressCallback onProgress,
    std::stop_token stopToken) noexcept
{
    try
    {
        const auto startTime = std::chrono::steady_clock::now();

        if (options.oldPath.empty() || options.newPath.empty() || options.outputPatchFilePath.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "CreateOptions requires oldPath, newPath, and outputPatchFilePath"));
        }
        if (stopToken.stop_requested())
        {
            return std::unexpected(makeError(ErrorCode::Cancelled, "Diff generation cancelled"));
        }

        if (Format::usesZstd(options.format))
        {
#if !HES_DELTA_HAS_ZSTD
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "Zstd support is disabled in this HesDelta build"));
#endif
        }
        else if (Format::usesLzma2(options.format))
        {
#if !HES_DELTA_HAS_LZMA2
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "LZMA2 support is disabled in this HesDelta build"));
#endif
        }

        std::error_code ec;
        if (!options.overwriteOutput && std::filesystem::exists(options.outputPatchFilePath, ec))
        {
            return std::unexpected(makeError(ErrorCode::OutputNotEmpty, "outputPatchFilePath already exists"));
        }

        const std::size_t hw = std::max<std::size_t>(1u, std::thread::hardware_concurrency());
        const std::size_t threadCount = (options.threadCount == 0)
                                            ? std::min<std::size_t>(8u, hw)
                                            : std::clamp<std::size_t>(options.threadCount, 1u, 16u);

#if HES_DELTA_HAS_ZSTD
        Internal::ZstdCompressPlugin zstdCompress(options.compressionLevel, threadCount);
#endif
#if HES_DELTA_HAS_LZMA2
        Internal::Lzma2CompressPlugin lzma2Compress(options.compressionLevel, threadCount);
#endif
        const hdiff_TCompress* compressPlugin = nullptr;
        if (Format::usesZstd(options.format))
        {
#if HES_DELTA_HAS_ZSTD
            compressPlugin = &zstdCompress.plugin;
#endif
        }
        else if (Format::usesLzma2(options.format))
        {
#if HES_DELTA_HAS_LZMA2
            compressPlugin = &lzma2Compress.plugin;
#endif
        }

        auto cleanupPatch = [&]() {
            std::error_code rmEc;
            std::filesystem::remove(options.outputPatchFilePath, rmEc);
        };

        // =====================================================================
        // Directory Diff Path (hdiff-dir-zstd / hdiff-dir-raw)
        // =====================================================================
        if (Format::isDirectoryFormat(options.format))
        {
#if !HES_DELTA_HAS_DIR_DIFF
            return std::unexpected(makeError(ErrorCode::FeatureDisabled, "Directory diff support is disabled in this HesDelta build"));
#else
            auto oldMan = buildSafeDirManifest(options.oldPath, options.excludeRelativePrefixes, stopToken);
            if (!oldMan) return std::unexpected(oldMan.error());
            auto newMan = buildSafeDirManifest(options.newPath, options.excludeRelativePrefixes, stopToken);
            if (!newMan) return std::unexpected(newMan.error());

            Safety::TreeHashOptions thOpts{};
            thOpts.algorithm               = Hes::Security::Hash::Algorithm::SHA256;
            thOpts.excludeRelativePrefixes = options.excludeRelativePrefixes;
            auto baseTree = Safety::TreeHasher::compute(options.oldPath, thOpts, stopToken);
            if (!baseTree) return std::unexpected(baseTree.error());
            auto targetTree = Safety::TreeHasher::compute(options.newPath, thOpts, stopToken);
            if (!targetTree) return std::unexpected(targetTree.error());

            // Output stream allows random seek/write because dir_diff rewrites header lengths at end!
            const std::uint64_t maxOutBytes = std::max<std::uint64_t>(
                newMan->second * 2u + 64ull * 1024ull * 1024ull,
                256ull * 1024ull * 1024ull);
            Internal::GuardedOutputFileStream outStream;
            if (auto r = outStream.open(options.outputPatchFilePath, maxOutBytes, newMan->second, onProgress, stopToken); !r)
            {
                return std::unexpected(r.error());
            }

            THDiffSets sets{};
            sets.isDiffInMem            = options.useStreamDiff ? hpatch_FALSE : hpatch_TRUE;
            sets.isSingleCompressedDiff = hpatch_FALSE;
            sets.isWindowDiff           = hpatch_FALSE;
            sets.isWindowDiffMode       = hpatch_FALSE;
            sets.isUseBigCacheMatch     = hpatch_FALSE;
            sets.isCheckNotEqual        = hpatch_FALSE;
            sets.matchScore             = static_cast<size_t>(std::clamp(options.minSingleMatchScore, 0, 16));
            sets.patchStepMemSize       = kDefaultPatchStepMemSize;
            sets.matchBlockSize         = kMatchBlockSize_default;
            sets.threadNum              = threadCount;
            sets.threadNumSearch_s      = threadCount;

            SimpleDirDiffListener listener;
            try
            {
                dir_diff(
                    &listener,
                    oldMan->first,
                    newMan->first,
                    outStream.stream(),
                    compressPlugin,
                    nullptr, // Integrity is cryptographically verified via TreeHash-v1 + Manifest Ed25519
                    sets,
                    kMaxOpenFileNumber_default_diff);
            }
            catch (const std::bad_alloc&)
            {
                (void)outStream.close();
                cleanupPatch();
                return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory during HDiffPatch dir_diff"));
            }
            catch (const std::exception& ex)
            {
                (void)outStream.close();
                cleanupPatch();
                if (stopToken.stop_requested() || outStream.abortReason() == ErrorCode::Cancelled)
                {
                    return std::unexpected(makeError(ErrorCode::Cancelled, "Directory diff cancelled"));
                }
                return std::unexpected(makeError(ErrorCode::DiffCreateFailed, std::string("dir_diff failed: ") + ex.what()));
            }

            if (auto cl = outStream.close(); !cl)
            {
                cleanupPatch();
                return std::unexpected(cl.error());
            }

            auto patchSha = Hes::Security::Hash::computeFile(
                Hes::Security::Hash::Algorithm::SHA256,
                options.outputPatchFilePath);
            if (!patchSha)
            {
                cleanupPatch();
                return std::unexpected(makeError(ErrorCode::IoError, std::string(patchSha.error().message())));
            }

            const std::uint64_t patchBytes = std::filesystem::file_size(options.outputPatchFilePath, ec);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - startTime);

            return CreateResult{
                .format         = options.format,
                .patchFilePath  = options.outputPatchFilePath,
                .patchSizeBytes = patchBytes,
                .patchSha256    = std::move(*patchSha),
                .baseTreeHash   = std::move(*baseTree),
                .targetTreeHash = std::move(*targetTree),
                .oldTotalBytes  = oldMan->second,
                .newTotalBytes  = newMan->second,
                .elapsed        = elapsed,
            };
#endif
        }

        // =====================================================================
        // Single-File Diff Path (hdiff-file-zstd / hdiff-file-raw)
        // =====================================================================
        if (!std::filesystem::is_regular_file(options.oldPath, ec) ||
            !std::filesystem::is_regular_file(options.newPath, ec))
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Single-file diff requires existing regular oldPath and newPath"));
        }

        auto baseSha = Hes::Security::Hash::computeFile(Hes::Security::Hash::Algorithm::SHA256, options.oldPath);
        if (!baseSha) return std::unexpected(makeError(ErrorCode::IoError, std::string(baseSha.error().message())));
        auto targetSha = Hes::Security::Hash::computeFile(Hes::Security::Hash::Algorithm::SHA256, options.newPath);
        if (!targetSha) return std::unexpected(makeError(ErrorCode::IoError, std::string(targetSha.error().message())));

        Internal::ReadOnlyFileStream oldStream;
        if (auto r = oldStream.open(options.oldPath, stopToken); !r) return std::unexpected(r.error());
        Internal::ReadOnlyFileStream newStream;
        if (auto r = newStream.open(options.newPath, stopToken); !r) return std::unexpected(r.error());

        const std::uint64_t oldSz = oldStream.size();
        const std::uint64_t newSz = newStream.size();
        const std::uint64_t maxOut = std::max<std::uint64_t>(newSz * 2u + 16ull * 1024ull * 1024ull, 64ull * 1024ull * 1024ull);

        Internal::GuardedOutputFileStream outStream;
        if (auto r = outStream.open(options.outputPatchFilePath, maxOut, newSz, onProgress, stopToken); !r)
        {
            return std::unexpected(r.error());
        }

        try
        {
            if (options.useStreamDiff || oldSz > 256ull * 1024ull * 1024ull || newSz > 256ull * 1024ull * 1024ull)
            {
                hdiff_TMTSets_s mt{};
                mt.threadNum          = threadCount;
                mt.threadNumForSearch = 1;
                mt.newDataIsMTSafe    = false;
                mt.oldDataIsMTSafe    = false;
                create_single_compressed_diff_stream(
                    newStream.stream(),
                    oldStream.stream(),
                    outStream.stream(),
                    compressPlugin,
                    kDefaultPatchStepMemSize,
                    kMatchBlockSize_default,
                    &mt);
            }
            else
            {
                std::vector<unsigned char> oldBuf(static_cast<std::size_t>(oldSz));
                std::vector<unsigned char> newBuf(static_cast<std::size_t>(newSz));
                if (oldSz > 0 && !oldStream.stream()->read(oldStream.stream(), 0, oldBuf.data(), oldBuf.data() + oldSz))
                {
                    (void)outStream.close();
                    cleanupPatch();
                    return std::unexpected(makeError(oldStream.wasCancelled() ? ErrorCode::Cancelled : ErrorCode::IoError, "Failed reading old file"));
                }
                if (newSz > 0 && !newStream.stream()->read(newStream.stream(), 0, newBuf.data(), newBuf.data() + newSz))
                {
                    (void)outStream.close();
                    cleanupPatch();
                    return std::unexpected(makeError(newStream.wasCancelled() ? ErrorCode::Cancelled : ErrorCode::IoError, "Failed reading new file"));
                }
                create_single_compressed_diff(
                    newBuf.data(),
                    newBuf.data() + newBuf.size(),
                    oldBuf.data(),
                    oldBuf.data() + oldBuf.size(),
                    outStream.stream(),
                    compressPlugin,
                    kDefaultPatchStepMemSize,
                    std::clamp(options.minSingleMatchScore, 0, 16),
                    false,
                    threadCount);
            }
        }
        catch (const std::bad_alloc&)
        {
            (void)outStream.close();
            cleanupPatch();
            return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory during single-file diff"));
        }
        catch (const std::exception& ex)
        {
            (void)outStream.close();
            cleanupPatch();
            if (stopToken.stop_requested() || outStream.abortReason() == ErrorCode::Cancelled)
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "Single-file diff cancelled"));
            }
            return std::unexpected(makeError(ErrorCode::DiffCreateFailed, std::string("Single-file diff failed: ") + ex.what()));
        }

        if (auto cl = outStream.close(); !cl)
        {
            cleanupPatch();
            return std::unexpected(cl.error());
        }

        auto patchSha = Hes::Security::Hash::computeFile(
            Hes::Security::Hash::Algorithm::SHA256,
            options.outputPatchFilePath);
        if (!patchSha)
        {
            cleanupPatch();
            return std::unexpected(makeError(ErrorCode::IoError, std::string(patchSha.error().message())));
        }

        const std::uint64_t patchBytes = std::filesystem::file_size(options.outputPatchFilePath, ec);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTime);

        return CreateResult{
            .format         = options.format,
            .patchFilePath  = options.outputPatchFilePath,
            .patchSizeBytes = patchBytes,
            .patchSha256    = std::move(*patchSha),
            .baseTreeHash   = std::move(*baseSha),
            .targetTreeHash = std::move(*targetSha),
            .oldTotalBytes  = oldSz,
            .newTotalBytes  = newSz,
            .elapsed        = elapsed,
        };
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory in PatchGenerator::create"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::DiffCreateFailed, ex.what()));
    }
}

} // namespace Hes::Delta::Diff
#endif
