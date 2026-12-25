#pragma once

#include <Hes/Delta/Core/Limits.h>
#include <Hes/Delta/Core/Progress.h>
#include <Hes/Delta/Core/Result.h>

#include <libHDiffPatch/HPatch/patch_types.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdio>
#endif

namespace Hes::Delta::Internal
{

[[nodiscard]] std::string           pathToUtf8(const std::filesystem::path& p);
[[nodiscard]] std::filesystem::path utf8ToPath(std::string_view utf8);
[[nodiscard]] std::optional<std::uint64_t> availableDiskSpaceBytes(const std::filesystem::path& p) noexcept;
[[nodiscard]] bool                  isSymlinkOrReparsePoint(const std::filesystem::path& p) noexcept;

// Read-only OS file stream adapter (Windows: GENERIC_READ + FILE_SHARE_READ, no write sharing,
// with automatic \\?\ long-path support). Zero TOCTOU concurrent mutation while patching!
class ReadOnlyFileStream
{
public:
    ReadOnlyFileStream() noexcept = default;
    ~ReadOnlyFileStream() noexcept;

    ReadOnlyFileStream(const ReadOnlyFileStream&)            = delete;
    ReadOnlyFileStream& operator=(const ReadOnlyFileStream&) = delete;

    [[nodiscard]] Result<void> open(
        const std::filesystem::path& filePath,
        std::stop_token stopToken = {}) noexcept;

    void close() noexcept;

    [[nodiscard]] const hpatch_TStreamInput* stream() const noexcept { return &m_stream; }
    [[nodiscard]] std::uint64_t              size() const noexcept { return m_stream.streamSize; }
    [[nodiscard]] bool                       wasCancelled() const noexcept { return m_cancelled.load(std::memory_order_acquire); }

private:
    static hpatch_BOOL readCallback(
        const hpatch_TStreamInput* stream,
        hpatch_StreamPos_t readFromPos,
        unsigned char* out_data,
        unsigned char* out_data_end);

    hpatch_TStreamInput m_stream{};
    std::stop_token     m_stopToken;
    std::atomic<bool>   m_cancelled{false};
    std::uint64_t       m_bytesSinceCheck{0};
#ifdef _WIN32
    HANDLE m_handle{INVALID_HANDLE_VALUE};
#else
    std::FILE* m_file{nullptr};
#endif
};

// Guarded writeable OS file stream adapter supporting sequential + random write/readback (for HDiff
// header patching & single-file output), enforcing maxBytes ceiling, stop_token, and throttled progress.
class GuardedOutputFileStream
{
public:
    GuardedOutputFileStream() noexcept = default;
    ~GuardedOutputFileStream() noexcept;

    GuardedOutputFileStream(const GuardedOutputFileStream&)            = delete;
    GuardedOutputFileStream& operator=(const GuardedOutputFileStream&) = delete;

    [[nodiscard]] Result<void> open(
        const std::filesystem::path& filePath,
        std::uint64_t maxWritableBytes,
        std::uint64_t expectedTotalBytes = 0,
        Core::ProgressCallback onProgress = {},
        std::stop_token stopToken = {}) noexcept;

    [[nodiscard]] Result<void> close() noexcept;

    [[nodiscard]] const hpatch_TStreamOutput* stream() const noexcept { return &m_stream; }
    [[nodiscard]] std::uint64_t               bytesWritten() const noexcept { return m_maxWrittenPos; }
    [[nodiscard]] ErrorCode                   abortReason() const noexcept { return m_abortReason; }

private:
    static hpatch_BOOL writeCallback(
        const hpatch_TStreamOutput* stream,
        hpatch_StreamPos_t writeToPos,
        const unsigned char* data,
        const unsigned char* data_end);

    static hpatch_BOOL readWritedCallback(
        const hpatch_TStreamOutput* stream,
        hpatch_StreamPos_t readFromPos,
        unsigned char* out_data,
        unsigned char* out_data_end);

    hpatch_TStreamOutput                  m_stream{};
    std::uint64_t                         m_maxWritableBytes{0};
    std::uint64_t                         m_expectedTotalBytes{0};
    std::uint64_t                         m_maxWrittenPos{0};
    std::uint64_t                         m_bytesSinceProgress{0};
    std::chrono::steady_clock::time_point m_lastProgressTime{};
    Core::ProgressCallback                m_onProgress;
    std::stop_token                       m_stopToken;
    ErrorCode                             m_abortReason{ErrorCode::None};
#ifdef _WIN32
    HANDLE m_handle{INVALID_HANDLE_VALUE};
#else
    std::FILE* m_file{nullptr};
#endif
};

// Lightweight wrapper around any hpatch_TStreamOutput (e.g. TDirPatcher's newDirStream) to inject
// cumulative byte limits, stop_token cancellation, and throttled progress callbacks.
class GuardedStreamOutputProxy
{
public:
    GuardedStreamOutputProxy(
        const hpatch_TStreamOutput* inner,
        std::uint64_t maxTotalBytes,
        std::uint64_t expectedTotalBytes,
        std::uint64_t totalFiles,
        Core::ProgressCallback onProgress,
        std::stop_token stopToken) noexcept;

    [[nodiscard]] const hpatch_TStreamOutput* stream() const noexcept { return &m_proxy; }
    [[nodiscard]] std::uint64_t               bytesWritten() const noexcept { return m_totalWritten; }
    [[nodiscard]] ErrorCode                   abortReason() const noexcept { return m_abortReason; }
    void                                      addExternalBytes(std::uint64_t n, std::string_view relPath) noexcept;
    void                                      incrementFiles(std::string_view relPath) noexcept;

private:
    static hpatch_BOOL writeCallback(
        const hpatch_TStreamOutput* stream,
        hpatch_StreamPos_t writeToPos,
        const unsigned char* data,
        const unsigned char* data_end);

    void maybeReportProgress(std::string_view relPath, bool force = false) noexcept;

    const hpatch_TStreamOutput*           m_inner{nullptr};
    hpatch_TStreamOutput                  m_proxy{};
    std::uint64_t                         m_maxTotalBytes{0};
    std::uint64_t                         m_expectedTotalBytes{0};
    std::uint64_t                         m_totalWritten{0};
    std::uint64_t                         m_filesWritten{0};
    std::uint64_t                         m_totalFiles{0};
    std::uint64_t                         m_bytesSinceProgress{0};
    std::chrono::steady_clock::time_point m_lastProgressTime{};
    Core::ProgressCallback                m_onProgress;
    std::stop_token                       m_stopToken;
    ErrorCode                             m_abortReason{ErrorCode::None};
};

} // namespace Hes::Delta::Internal
