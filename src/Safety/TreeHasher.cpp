#include <Hes/Delta/Safety/TreeHasher.h>
#include <Hes/Delta/Safety/PathSanitizer.h>

#include <Hes/Security/Hash/Hash.h>
#include <Hes/Security/Hash/Hasher.h>

#include <algorithm>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Hes::Delta::Safety
{
namespace
{

bool isReparsePointWin32(const std::filesystem::path& p) noexcept
{
#ifdef _WIN32
    const DWORD attrs = GetFileAttributesW(p.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
#else
    (void)p;
    return false;
#endif
}

bool isExcluded(std::string_view relPosix, const std::vector<std::string>& prefixes) noexcept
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

} // namespace

Result<Hes::Security::Hash::Digest> TreeHasher::compute(
    const std::filesystem::path& rootDir,
    const TreeHashOptions& options,
    std::stop_token stopToken) noexcept
{
    try
    {
        std::error_code ec;
        if (!std::filesystem::exists(rootDir, ec) || !std::filesystem::is_directory(rootDir, ec))
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "TreeHasher rootDir does not exist or is not a directory"));
        }
        if (options.rejectSymlinks &&
            (std::filesystem::is_symlink(rootDir, ec) || isReparsePointWin32(rootDir)))
        {
            return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "TreeHasher rootDir cannot be a symlink or reparse point"));
        }

        struct FileEntry
        {
            std::string           relativePosix;
            std::filesystem::path fullPath;
            std::uint64_t         sizeBytes{0};
        };

        std::vector<FileEntry> files;
        CaseConflictTracker    caseTracker;

        std::filesystem::recursive_directory_iterator it(
            rootDir,
            std::filesystem::directory_options::none,
            ec);
        if (ec)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "Failed to iterate directory: " + ec.message()));
        }

        for (; it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        {
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Directory iteration error: " + ec.message()));
            }
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "TreeHash computation cancelled"));
            }

            const auto& entryPath = it->path();
            const auto  st        = it->symlink_status(ec);
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to query symlink_status: " + ec.message()));
            }

            if (options.rejectSymlinks &&
                (std::filesystem::is_symlink(st) || isReparsePointWin32(entryPath)))
            {
                return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Symlink or reparse point rejected by TreeHasher"));
            }

            const auto relPath = std::filesystem::relative(entryPath, rootDir, ec);
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to compute relative path: " + ec.message()));
            }
            const auto u8 = relPath.generic_u8string();
            const std::string relStr(reinterpret_cast<const char*>(u8.data()), u8.size());

            if (isExcluded(relStr, options.excludeRelativePrefixes))
            {
                if (std::filesystem::is_directory(st))
                {
                    it.disable_recursion_pending();
                }
                continue;
            }

            if (std::filesystem::is_directory(st))
            {
                continue; // Empty directories are explicitly excluded from TreeHash-v1 (Docs/02 §4.1)
            }
            if (!std::filesystem::is_regular_file(st))
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Non-regular file encountered in TreeHasher"));
            }

            auto safe = PathSanitizer::resolveSafeChildPath(rootDir, relStr);
            if (!safe)
            {
                return std::unexpected(safe.error());
            }
            if (auto cc = caseTracker.registerPath(safe->relativePosix, CaseConflictTracker::EntryKind::File); !cc)
            {
                return std::unexpected(cc.error());
            }

            const auto fsize = std::filesystem::file_size(entryPath, ec);
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to query file size: " + ec.message()));
            }

            files.push_back(FileEntry{
                .relativePosix = std::move(safe->relativePosix),
                .fullPath      = entryPath,
                .sizeBytes     = fsize,
            });
        }

        // Strict original exact UTF-8 unsigned byte order sort (Docs/02 §4.1)
        std::sort(files.begin(), files.end(), [](const FileEntry& a, const FileEntry& b) {
            return std::lexicographical_compare(
                reinterpret_cast<const unsigned char*>(a.relativePosix.data()),
                reinterpret_cast<const unsigned char*>(a.relativePosix.data() + a.relativePosix.size()),
                reinterpret_cast<const unsigned char*>(b.relativePosix.data()),
                reinterpret_cast<const unsigned char*>(b.relativePosix.data() + b.relativePosix.size()));
        });

        auto treeHasher = Hes::Security::Hash::Hasher::create(options.algorithm);
        if (!treeHasher)
        {
            return std::unexpected(makeError(
                ErrorCode::IoError,
                "Failed to initialize Hes::Security::Hash::Hasher: " + std::string(treeHasher.error().message())));
        }

        for (const auto& f : files)
        {
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "TreeHash computation cancelled"));
            }

            auto fileDigest = Hes::Security::Hash::computeFile(options.algorithm, f.fullPath);
            if (!fileDigest)
            {
                return std::unexpected(makeError(
                    ErrorCode::IoError,
                    "Failed to hash file '" + f.relativePosix + "': " + std::string(fileDigest.error().message())));
            }

            // TreeHash-v1 exact byte format:
            //   0x46 0x00 exact_utf8_relative_path 0x00 ascii_decimal_size 0x00 lowercase_hex_digest 0x0A
            std::string record;
            const std::string sizeStr = std::to_string(f.sizeBytes);
            const std::string hexStr  = fileDigest->toHex(false);
            record.reserve(1 + 1 + f.relativePosix.size() + 1 + sizeStr.size() + 1 + hexStr.size() + 1);
            record.push_back(static_cast<char>(0x46));
            record.push_back('\0');
            record.append(f.relativePosix);
            record.push_back('\0');
            record.append(sizeStr);
            record.push_back('\0');
            record.append(hexStr);
            record.push_back(static_cast<char>(0x0A));

            if (auto u = treeHasher->update(Hes::Security::asBytes(record)); !u)
            {
                return std::unexpected(makeError(ErrorCode::IoError, std::string(u.error().message())));
            }
        }

        auto finalDigest = treeHasher->finalize();
        if (!finalDigest)
        {
            return std::unexpected(makeError(ErrorCode::IoError, std::string(finalDigest.error().message())));
        }
        return std::move(*finalDigest);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory in TreeHasher::compute"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

} // namespace Hes::Delta::Safety
