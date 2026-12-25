#include <Hes/Delta/Safety/PathSanitizer.h>

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <vector>

namespace Hes::Delta::Safety
{
namespace
{

bool isWindowsReservedStem(std::string_view stemUpper) noexcept
{
    if (stemUpper == "CON" || stemUpper == "PRN" || stemUpper == "AUX" || stemUpper == "NUL")
    {
        return true;
    }
    if (stemUpper.size() == 4)
    {
        const bool isCom = stemUpper.starts_with("COM");
        const bool isLpt = stemUpper.starts_with("LPT");
        if ((isCom || isLpt) && stemUpper[3] >= '1' && stemUpper[3] <= '9')
        {
            return true;
        }
    }
    return false;
}

bool hasIllegalFilenameChar(std::string_view seg) noexcept
{
    for (const char ch : seg)
    {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u <= 0x1Fu || u == 0x7Fu)
        {
            return true;
        }
        switch (ch)
        {
        case '<':
        case '>':
        case ':': // Blocks Windows drive letters AND NTFS ADS (foo:bar)
        case '"':
        case '|':
        case '?':
        case '*':
            return true;
        default:
            break;
        }
    }
    return false;
}

std::filesystem::path utf8ToPath(std::string_view s)
{
    return std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(s.data()),
        s.size()));
}

} // namespace

bool PathSanitizer::isValidUtf8(std::string_view text) noexcept
{
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 0x00u)
        {
            return false; // NUL forbidden in paths
        }
        if (c <= 0x7Fu)
        {
            ++i;
            continue;
        }
        std::size_t needed = 0;
        std::uint32_t cp   = 0;
        if ((c & 0xE0u) == 0xC0u)      { needed = 1; cp = c & 0x1Fu; }
        else if ((c & 0xF0u) == 0xE0u) { needed = 2; cp = c & 0x0Fu; }
        else if ((c & 0xF8u) == 0xF0u) { needed = 3; cp = c & 0x07u; }
        else                           { return false; }

        if (i + needed >= n) return false;
        for (std::size_t k = 1; k <= needed; ++k)
        {
            const unsigned char cc = static_cast<unsigned char>(text[i + k]);
            if ((cc & 0xC0u) != 0x80u) return false;
            cp = (cp << 6u) | (cc & 0x3Fu);
        }
        // Reject overlong encodings, UTF-16 surrogates, and > U+10FFFF
        if ((needed == 1 && cp < 0x80u) ||
            (needed == 2 && cp < 0x800u) ||
            (needed == 3 && cp < 0x10000u) ||
            (cp >= 0xD800u && cp <= 0xDFFFu) ||
            cp > 0x10FFFFu)
        {
            return false;
        }
        i += needed + 1;
    }
    return true;
}

std::string PathSanitizer::caseFoldAscii(std::string_view text) noexcept
{
    try
    {
        std::string out(text);
        for (char& c : out)
        {
            if (c >= 'A' && c <= 'Z')
            {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return out;
    }
    catch (...)
    {
        return {};
    }
}

Result<SafeChildPath> PathSanitizer::resolveSafeChildPath(
    const std::filesystem::path& rootDir,
    std::string_view untrustedRelativePath,
    const Core::ResourceLimits& limits) noexcept
{
    try
    {
        if (untrustedRelativePath.empty() || untrustedRelativePath.size() > limits.maxPathBytes)
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Relative path is empty or exceeds maxPathBytes"));
        }
        if (!isValidUtf8(untrustedRelativePath))
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Relative path contains invalid UTF-8 or NUL"));
        }

        // Reject leading '/', '\', UNC, or Windows drive prefix (e.g. "C:")
        if (untrustedRelativePath.front() == '/' || untrustedRelativePath.front() == '\\')
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Absolute or UNC path is not allowed"));
        }
        if (untrustedRelativePath.size() >= 2 && untrustedRelativePath[1] == ':')
        {
            return std::unexpected(makeError(ErrorCode::UnsafePath, "Drive-prefixed path is not allowed"));
        }

        // Normalize backslashes to '/' and split into segments, rejecting empty segments ("a//b" or trailing "/")
        std::string normalized;
        normalized.reserve(untrustedRelativePath.size());
        std::vector<std::string_view> segments;

        std::string scratch(untrustedRelativePath);
        for (char& c : scratch)
        {
            if (c == '\\') c = '/';
        }

        std::size_t start = 0;
        while (start <= scratch.size())
        {
            const std::size_t slash = scratch.find('/', start);
            const std::size_t end   = (slash == std::string::npos) ? scratch.size() : slash;
            const std::string_view seg(scratch.data() + start, end - start);

            if (seg.empty())
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Empty path segment or trailing slash not allowed"));
            }
            if (seg == "." || seg == "..")
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Dot or parent traversal segment not allowed"));
            }
            if (seg.back() == '.' || seg.back() == ' ')
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Trailing dot or space in path segment not allowed"));
            }
            if (hasIllegalFilenameChar(seg))
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Illegal character or NTFS ADS colon in path segment"));
            }

            // Check Windows reserved device names (including with extension, e.g. "NUL.txt")
            const std::size_t dotPos = seg.find('.');
            const std::string_view stem = (dotPos == std::string_view::npos) ? seg : seg.substr(0, dotPos);
            std::string stemUpper(stem);
            for (char& ch : stemUpper)
            {
                if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
            }
            if (isWindowsReservedStem(stemUpper))
            {
                return std::unexpected(makeError(ErrorCode::UnsafePath, "Windows reserved device name not allowed"));
            }

            segments.push_back(seg);
            if (segments.size() > limits.maxPathDepth)
            {
                return std::unexpected(makeError(ErrorCode::ResourceLimitExceeded, "Path nesting depth exceeds maxPathDepth"));
            }

            if (!normalized.empty()) normalized.push_back('/');
            normalized.append(seg);

            if (slash == std::string::npos) break;
            start = slash + 1;
        }

        std::filesystem::path resolved = rootDir;
        for (const auto seg : segments)
        {
            resolved /= utf8ToPath(seg);
        }

        return SafeChildPath{
            .relativePosix = std::move(normalized),
            .resolvedFull  = std::move(resolved),
        };
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory in PathSanitizer"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::UnsafePath, ex.what()));
    }
}

struct CaseConflictTracker::Impl
{
    std::unordered_map<std::string, std::pair<std::string, EntryKind>> seen;
};

CaseConflictTracker::CaseConflictTracker() noexcept
    : m_impl(std::make_unique<Impl>())
{
}

CaseConflictTracker::~CaseConflictTracker() noexcept = default;
CaseConflictTracker::CaseConflictTracker(CaseConflictTracker&&) noexcept = default;
CaseConflictTracker& CaseConflictTracker::operator=(CaseConflictTracker&&) noexcept = default;

Result<void> CaseConflictTracker::registerPath(std::string_view relativePosix, EntryKind kind) noexcept
{
    try
    {
        if (!m_impl) m_impl = std::make_unique<Impl>();

        // Register all parent prefixes as directories to detect file/dir name collisions
        std::size_t pos = 0;
        while ((pos = relativePosix.find('/', pos)) != std::string_view::npos)
        {
            const std::string_view dirPrefix = relativePosix.substr(0, pos);
            const std::string foldedDir = PathSanitizer::caseFoldAscii(dirPrefix);
            if (const auto it = m_impl->seen.find(foldedDir); it != m_impl->seen.end())
            {
                if (it->second.second != EntryKind::Directory)
                {
                    return std::unexpected(makeError(
                        ErrorCode::CaseConflictPath,
                        "File/directory conflict on prefix: " + std::string(dirPrefix)));
                }
                if (it->second.first != dirPrefix)
                {
                    return std::unexpected(makeError(
                        ErrorCode::CaseConflictPath,
                        "Case-folding directory collision: " + std::string(dirPrefix) + " vs " + it->second.first));
                }
            }
            else
            {
                m_impl->seen.emplace(foldedDir, std::pair{std::string(dirPrefix), EntryKind::Directory});
            }
            ++pos;
        }

        const std::string folded = PathSanitizer::caseFoldAscii(relativePosix);
        if (const auto it = m_impl->seen.find(folded); it != m_impl->seen.end())
        {
            if (kind == EntryKind::Directory && it->second.second == EntryKind::Directory &&
                it->second.first == relativePosix)
            {
                return {};
            }
            return std::unexpected(makeError(
                ErrorCode::CaseConflictPath,
                "Duplicate or case-conflicting path: " + std::string(relativePosix) + " vs " + it->second.first));
        }
        m_impl->seen.emplace(folded, std::pair{std::string(relativePosix), kind});
        return {};
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory in CaseConflictTracker"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::CaseConflictPath, ex.what()));
    }
}

} // namespace Hes::Delta::Safety
