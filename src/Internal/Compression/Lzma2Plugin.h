#pragma once

#include <Hes/Delta/Config.h>

#include <libHDiffPatch/HPatch/patch_types.h>
#if HES_DELTA_HAS_DIFF
    #include <libHDiffPatch/HDiff/diff_types.h>
#endif

#include <cstddef>

namespace Hes::Delta::Internal
{

#if HES_DELTA_HAS_LZMA2

// Per-session LZMA2 decompress plugin with strict dictionary-size bomb guard.
// `plugin` MUST stay first member for standard-layout pointer cast in C callbacks.
struct Lzma2DecompressPlugin
{
    hpatch_TDecompress plugin{};
    std::size_t        maxDictionaryBytes{64u * 1024u * 1024u};

    explicit Lzma2DecompressPlugin(std::size_t maxDictBytes = 64u * 1024u * 1024u) noexcept;
};

#if HES_DELTA_HAS_DIFF
// Per-session LZMA2 compress plugin for HDiffPatch (level 0..9, configurable threads).
struct Lzma2CompressPlugin
{
    hdiff_TCompress plugin{};
    int             compressionLevel{7};
    std::size_t     dictSizeBytes{8u * 1024u * 1024u};
    int             threadCount{1};

    explicit Lzma2CompressPlugin(int level = 7, std::size_t threads = 1) noexcept;
};
#endif

#endif // HES_DELTA_HAS_LZMA2

} // namespace Hes::Delta::Internal
