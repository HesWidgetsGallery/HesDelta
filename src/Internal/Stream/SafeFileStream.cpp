#include "Internal/Stream/SafeFileStream.h"

#include <algorithm>
#include <cstring>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Hes::Delta::Internal
{
namespace
{

constexpr std::uint64_t kCancelCheckStrideBytes  = 256ull * 1024ull;
constexpr std::uint64_t kProgressStrideBytes     = 512ull * 1024ull;
constexpr auto          kProgressThrottleMs      = std::chrono::milliseconds{100};

#ifdef _WIN32
std::wstring toWinLongPathW(const std::filesystem::path& p)
{
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(p, ec);
    std::wstring w = ec ? p.wstring() : abs.wstring();
    for (wchar_t& c : w)
    {
        if (c == L'/') c = L'\\';
    }
    if (w.size() >= 240 && !w.starts_with(L"\\\\?\\"))
    {
        if (w.starts_with(L"\\\\"))
        {
            w = L"\\\\?\\UNC\\" + w.substr(2);
        }
        else
        {
            w = L"\\\\?\\" + w;
        }
    }
    return w;
}
#endif

} // namespace

std::string pathToUtf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path utf8ToPath(std::string_view utf8)
{
    return std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(utf8.data()),
        utf8.size()));
}

std::optional<std::uint64_t> availableDiskSpaceBytes(const std::filesystem::path& p) noexcept
{
    try
    {
        std::error_code ec;
        auto probe = p;
        while (!probe.empty() && !std::filesystem::exists(probe, ec))
        {
            const auto parent = probe.parent_path();
            if (parent == probe) break;
            probe = parent;
        }
        const auto sp = std::filesystem::space(probe.empty() ? std::filesystem::current_path(ec) : probe, ec);
        if (ec) return std::nullopt;
        return static_cast<std::uint64_t>(sp.available);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

bool isSymlinkOrReparsePoint(const std::filesystem::path& p) noexcept
{
    std::error_code ec;
    if (std::filesystem::is_symlink(p, ec)) return true;
#ifdef _WIN32
    const std::wstring lp = toWinLongPathW(p);
    const DWORD attrs = GetFileAttributesW(lp.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        return true;
    }
#endif
    return false;
}

// ---------------------------------------------------------------------------
// ReadOnlyFileStream
// ---------------------------------------------------------------------------
ReadOnlyFileStream::~ReadOnlyFileStream() noexcept
{
    close();
}

Result<void> ReadOnlyFileStream::open(
    const std::filesystem::path& filePath,
    std::stop_token stopToken) noexcept
{
    try
    {
        close();
        m_stopToken = std::move(stopToken);
        m_cancelled.store(false, std::memory_order_release);
        m_bytesSinceCheck = 0;

        if (isSymlinkOrReparsePoint(filePath))
        {
            return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Refusing to open symlink/reparse point"));
        }

#ifdef _WIN32
        const std::wstring longPath = toWinLongPathW(filePath);
        // GENERIC_READ + FILE_SHARE_READ ONLY (denies concurrent writers during patch!)
        HANDLE h = CreateFileW(
            longPath.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
            nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            const DWORD err = GetLastError();
            if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION)
            {
                return std::unexpected(makeError(ErrorCode::FileLocked, "Read-only input file is locked by another writer"));
            }
            return std::unexpected(makeError(ErrorCode::IoError, "CreateFileW(read) failed, win32=" + std::to_string(err)));
        }

        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0)
        {
            CloseHandle(h);
            return std::unexpected(makeError(ErrorCode::IoError, "GetFileSizeEx failed"));
        }
        m_handle            = h;
        m_stream.streamSize = static_cast<hpatch_StreamPos_t>(sz.QuadPart);
#else
        int flags = O_RDONLY;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int fd = ::open(filePath.c_str(), flags);
        if (fd < 0)
        {
            if (errno == ELOOP)
            {
                return std::unexpected(makeError(ErrorCode::SymlinkNotAllowed, "Refusing to open symlink"));
            }
            return std::unexpected(makeError(ErrorCode::IoError, "open(read) failed, errno=" + std::to_string(errno)));
        }
        struct stat st{};
        if (::fstat(fd, &st) != 0 || st.st_size < 0)
        {
            ::close(fd);
            return std::unexpected(makeError(ErrorCode::IoError, "fstat failed"));
        }
        m_fd                = fd;
        m_stream.streamSize = static_cast<hpatch_StreamPos_t>(st.st_size);
#endif
        m_stream.streamImport = this;
        m_stream.read         = &ReadOnlyFileStream::readCallback;
        return {};
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

void ReadOnlyFileStream::close() noexcept
{
#ifdef _WIN32
    if (m_handle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
    }
#else
    if (m_fd >= 0)
    {
        ::close(m_fd);
        m_fd = -1;
    }
#endif
    m_stream = {};
}

hpatch_BOOL ReadOnlyFileStream::readCallback(
    const hpatch_TStreamInput* stream,
    hpatch_StreamPos_t readFromPos,
    unsigned char* out_data,
    unsigned char* out_data_end)
{
    auto* self = static_cast<ReadOnlyFileStream*>(stream->streamImport);
    if (self == nullptr) return hpatch_FALSE;

    const std::size_t len = static_cast<std::size_t>(out_data_end - out_data);
    if (len == 0) return hpatch_TRUE;
    if (readFromPos > self->m_stream.streamSize || len > self->m_stream.streamSize - readFromPos)
    {
        return hpatch_FALSE;
    }

    self->m_bytesSinceCheck += len;
    if (self->m_bytesSinceCheck >= kCancelCheckStrideBytes)
    {
        self->m_bytesSinceCheck = 0;
        if (self->m_stopToken.stop_requested())
        {
            self->m_cancelled.store(true, std::memory_order_release);
            return hpatch_FALSE;
        }
    }

#ifdef _WIN32
    std::size_t offset = 0;
    while (offset < len)
    {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - offset, 16u * 1024u * 1024u));
        OVERLAPPED ov{};
        const std::uint64_t pos = readFromPos + offset;
        ov.Offset     = static_cast<DWORD>(pos & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>((pos >> 32u) & 0xFFFFFFFFull);
        DWORD bytesRead = 0;
        if (!ReadFile(self->m_handle, out_data + offset, chunk, &bytesRead, &ov) || bytesRead != chunk)
        {
            return hpatch_FALSE;
        }
        offset += bytesRead;
    }
    return hpatch_TRUE;
#else
    std::size_t offset = 0;
    while (offset < len)
    {
        const ssize_t n = ::pread(
            self->m_fd,
            out_data + offset,
            len - offset,
            static_cast<off_t>(readFromPos + offset));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return hpatch_FALSE;
        }
        if (n == 0) return hpatch_FALSE;
        offset += static_cast<std::size_t>(n);
    }
    return hpatch_TRUE;
#endif
}

// ---------------------------------------------------------------------------
// GuardedOutputFileStream
// ---------------------------------------------------------------------------
GuardedOutputFileStream::~GuardedOutputFileStream() noexcept
{
    (void)close();
}

Result<void> GuardedOutputFileStream::open(
    const std::filesystem::path& filePath,
    std::uint64_t maxWritableBytes,
    std::uint64_t expectedTotalBytes,
    Core::ProgressCallback onProgress,
    std::stop_token stopToken) noexcept
{
    try
    {
        (void)close();
        m_maxWritableBytes   = maxWritableBytes;
        m_expectedTotalBytes = expectedTotalBytes;
        m_maxWrittenPos      = 0;
        m_bytesSinceProgress = 0;
        m_lastProgressTime   = std::chrono::steady_clock::now();
        m_onProgress         = std::move(onProgress);
        m_stopToken          = std::move(stopToken);
        m_abortReason        = ErrorCode::None;

        std::error_code ec;
        if (!filePath.parent_path().empty())
        {
            std::filesystem::create_directories(filePath.parent_path(), ec);
            if (ec)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to create output parent directory: " + ec.message()));
            }
        }

#ifdef _WIN32
        const std::wstring longPath = toWinLongPathW(filePath);
        HANDLE h = CreateFileW(
            longPath.c_str(),
            GENERIC_WRITE | GENERIC_READ,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "CreateFileW(write) failed, win32=" + std::to_string(GetLastError())));
        }
        m_handle = h;
#else
        int flags = O_RDWR | O_CREAT | O_TRUNC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int fd = ::open(filePath.c_str(), flags, 0644);
        if (fd < 0)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "open(write) failed, errno=" + std::to_string(errno)));
        }
        m_fd = fd;
#endif
        m_stream.streamImport = this;
        m_stream.streamSize   = maxWritableBytes;
        m_stream.write        = &GuardedOutputFileStream::writeCallback;
        m_stream.read_writed  = &GuardedOutputFileStream::readWritedCallback;
        return {};
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

Result<void> GuardedOutputFileStream::close() noexcept
{
#ifdef _WIN32
    if (m_handle != INVALID_HANDLE_VALUE)
    {
        const BOOL flushed = FlushFileBuffers(m_handle);
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
        m_stream = {};
        if (!flushed)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "FlushFileBuffers failed"));
        }
    }
#else
    if (m_fd >= 0)
    {
        const int synced = ::fsync(m_fd);
        const int closed = ::close(m_fd);
        m_fd     = -1;
        m_stream = {};
        if (synced != 0 || closed != 0)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "fsync/close failed"));
        }
    }
#endif
    return {};
}

hpatch_BOOL GuardedOutputFileStream::writeCallback(
    const hpatch_TStreamOutput* stream,
    hpatch_StreamPos_t writeToPos,
    const unsigned char* data,
    const unsigned char* data_end)
{
    auto* self = static_cast<GuardedOutputFileStream*>(stream->streamImport);
    if (self == nullptr) return hpatch_FALSE;

    const std::size_t len = static_cast<std::size_t>(data_end - data);
    if (len == 0) return hpatch_TRUE;

    if (self->m_stopToken.stop_requested())
    {
        self->m_abortReason = ErrorCode::Cancelled;
        return hpatch_FALSE;
    }

    if (writeToPos > self->m_maxWritableBytes || len > self->m_maxWritableBytes - writeToPos)
    {
        self->m_abortReason = ErrorCode::ResourceLimitExceeded;
        return hpatch_FALSE;
    }

#ifdef _WIN32
    std::size_t offset = 0;
    while (offset < len)
    {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - offset, 16u * 1024u * 1024u));
        OVERLAPPED ov{};
        const std::uint64_t pos = writeToPos + offset;
        ov.Offset     = static_cast<DWORD>(pos & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>((pos >> 32u) & 0xFFFFFFFFull);
        DWORD written = 0;
        if (!WriteFile(self->m_handle, data + offset, chunk, &written, &ov) || written != chunk)
        {
            self->m_abortReason = ErrorCode::IoError;
            return hpatch_FALSE;
        }
        offset += written;
    }
#else
    std::size_t offset = 0;
    while (offset < len)
    {
        const ssize_t n = ::pwrite(
            self->m_fd,
            data + offset,
            len - offset,
            static_cast<off_t>(writeToPos + offset));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            self->m_abortReason = ErrorCode::IoError;
            return hpatch_FALSE;
        }
        if (n == 0)
        {
            self->m_abortReason = ErrorCode::IoError;
            return hpatch_FALSE;
        }
        offset += static_cast<std::size_t>(n);
    }
#endif

    const std::uint64_t endPos = writeToPos + len;
    if (endPos > self->m_maxWrittenPos)
    {
        self->m_maxWrittenPos = endPos;
    }

    self->m_bytesSinceProgress += len;
    if (self->m_onProgress)
    {
        const auto now = std::chrono::steady_clock::now();
        if (self->m_bytesSinceProgress >= kProgressStrideBytes || (now - self->m_lastProgressTime) >= kProgressThrottleMs)
        {
            self->m_bytesSinceProgress = 0;
            self->m_lastProgressTime   = now;
            try
            {
                self->m_onProgress(Core::Progress{
                    .bytesProcessed      = self->m_maxWrittenPos,
                    .totalBytes          = self->m_expectedTotalBytes,
                    .filesProcessed      = 0,
                    .totalFiles          = 1,
                    .currentRelativePath = {},
                });
            }
            catch (...)
            {
            }
        }
    }
    return hpatch_TRUE;
}

hpatch_BOOL GuardedOutputFileStream::readWritedCallback(
    const hpatch_TStreamOutput* stream,
    hpatch_StreamPos_t readFromPos,
    unsigned char* out_data,
    unsigned char* out_data_end)
{
    auto* self = static_cast<GuardedOutputFileStream*>(stream->streamImport);
    if (self == nullptr) return hpatch_FALSE;
    const std::size_t len = static_cast<std::size_t>(out_data_end - out_data);
    if (len == 0) return hpatch_TRUE;
    if (readFromPos > self->m_maxWrittenPos || len > self->m_maxWrittenPos - readFromPos)
    {
        return hpatch_FALSE;
    }
#ifdef _WIN32
    std::size_t offset = 0;
    while (offset < len)
    {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - offset, 16u * 1024u * 1024u));
        OVERLAPPED ov{};
        const std::uint64_t pos = readFromPos + offset;
        ov.Offset     = static_cast<DWORD>(pos & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>((pos >> 32u) & 0xFFFFFFFFull);
        DWORD bytesRead = 0;
        if (!ReadFile(self->m_handle, out_data + offset, chunk, &bytesRead, &ov) || bytesRead != chunk)
        {
            return hpatch_FALSE;
        }
        offset += bytesRead;
    }
    return hpatch_TRUE;
#else
    std::size_t offset = 0;
    while (offset < len)
    {
        const ssize_t n = ::pread(
            self->m_fd,
            out_data + offset,
            len - offset,
            static_cast<off_t>(readFromPos + offset));
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return hpatch_FALSE;
        }
        if (n == 0) return hpatch_FALSE;
        offset += static_cast<std::size_t>(n);
    }
    return hpatch_TRUE;
#endif
}

// ---------------------------------------------------------------------------
// GuardedStreamOutputProxy
// ---------------------------------------------------------------------------
GuardedStreamOutputProxy::GuardedStreamOutputProxy(
    const hpatch_TStreamOutput* inner,
    std::uint64_t maxTotalBytes,
    std::uint64_t expectedTotalBytes,
    std::uint64_t totalFiles,
    Core::ProgressCallback onProgress,
    std::stop_token stopToken) noexcept
    : m_inner(inner)
    , m_maxTotalBytes(maxTotalBytes)
    , m_expectedTotalBytes(expectedTotalBytes)
    , m_totalFiles(totalFiles)
    , m_lastProgressTime(std::chrono::steady_clock::now())
    , m_onProgress(std::move(onProgress))
    , m_stopToken(std::move(stopToken))
{
    m_proxy.streamImport = this;
    m_proxy.streamSize   = inner ? inner->streamSize : 0;
    m_proxy.write        = &GuardedStreamOutputProxy::writeCallback;
    m_proxy.read_writed  = nullptr;
}

void GuardedStreamOutputProxy::addExternalBytes(std::uint64_t n, std::string_view relPath) noexcept
{
    m_totalWritten       += n;
    m_bytesSinceProgress += n;
    maybeReportProgress(relPath, false);
}

void GuardedStreamOutputProxy::incrementFiles(std::string_view relPath) noexcept
{
    ++m_filesWritten;
    maybeReportProgress(relPath, false);
}

void GuardedStreamOutputProxy::maybeReportProgress(std::string_view relPath, bool force) noexcept
{
    if (!m_onProgress) return;
    const auto now = std::chrono::steady_clock::now();
    if (!force && m_bytesSinceProgress < kProgressStrideBytes && (now - m_lastProgressTime) < kProgressThrottleMs)
    {
        return;
    }
    m_bytesSinceProgress = 0;
    m_lastProgressTime   = now;
    try
    {
        m_onProgress(Core::Progress{
            .bytesProcessed      = m_totalWritten,
            .totalBytes          = m_expectedTotalBytes,
            .filesProcessed      = m_filesWritten,
            .totalFiles          = m_totalFiles,
            .currentRelativePath = std::string(relPath),
        });
    }
    catch (...)
    {
    }
}

hpatch_BOOL GuardedStreamOutputProxy::writeCallback(
    const hpatch_TStreamOutput* stream,
    hpatch_StreamPos_t writeToPos,
    const unsigned char* data,
    const unsigned char* data_end)
{
    auto* self = static_cast<GuardedStreamOutputProxy*>(stream->streamImport);
    if (self == nullptr || self->m_inner == nullptr) return hpatch_FALSE;

    const std::size_t len = static_cast<std::size_t>(data_end - data);
    if (self->m_stopToken.stop_requested())
    {
        self->m_abortReason = ErrorCode::Cancelled;
        return hpatch_FALSE;
    }
    if (self->m_maxTotalBytes > 0 && len > self->m_maxTotalBytes - std::min(self->m_totalWritten, self->m_maxTotalBytes))
    {
        self->m_abortReason = ErrorCode::ResourceLimitExceeded;
        return hpatch_FALSE;
    }

    if (!self->m_inner->write(self->m_inner, writeToPos, data, data_end))
    {
        return hpatch_FALSE;
    }

    self->m_totalWritten       += len;
    self->m_bytesSinceProgress += len;
    self->maybeReportProgress({}, false);
    return hpatch_TRUE;
}

} // namespace Hes::Delta::Internal
