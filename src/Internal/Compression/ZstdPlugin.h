#pragma once

#include <Hes/Delta/Config.h>

#include <libHDiffPatch/HPatch/patch_types.h>
#if HES_DELTA_HAS_DIFF
    #include <libHDiffPatch/HDiff/diff_types.h>
#endif

#include <cstddef>
#include <memory>

namespace Hes::Delta::Internal
{

#if HES_DELTA_HAS_ZSTD

// Per-session Zstandard decompress plugin (zero global mutable state, hidden zstd symbols).
struct ZstdDecompressPlugin
{
    hpatch_TDecompress plugin{};

    ZstdDecompressPlugin() noexcept;
};

#if HES_DELTA_HAS_DIFF
// Per-session Zstandard compress plugin for HDiffPatch (level 1..19, optional multithreading).
struct ZstdCompressPlugin
{
    hdiff_TCompress plugin{};
    int             compressionLevel{10};
    int             threadCount{1};

    explicit ZstdCompressPlugin(int level = 10, std::size_t threads = 1) noexcept;
};
#endif

#endif // HES_DELTA_HAS_ZSTD

} // namespace Hes::Delta::Internal
