#pragma once

#include <cstddef>
#include <cstdint>

namespace Hes::Delta::Core
{

// Safety & resource hard ceilings (Docs/04 §3) preventing patch bombs and OOM.
struct ResourceLimits
{
    std::uint64_t maxPatchFileBytes{2ull * 1024ull * 1024ull * 1024ull};   // 2 GiB
    std::uint64_t maxOutputTotalBytes{4ull * 1024ull * 1024ull * 1024ull}; // 4 GiB
    std::uint64_t maxSingleFileBytes{2ull * 1024ull * 1024ull * 1024ull};  // 2 GiB
    std::uint64_t maxFileCount{200000u};
    std::uint64_t maxDirCount{50000u};
    std::size_t   maxPathDepth{64u};
    std::size_t   maxPathBytes{1024u};
    std::uint32_t maxExpansionRatio{256u};                                 // 0 = disabled; enforced on net growth (new - old) when patch >= 1 MiB
    std::size_t   maxCacheMemoryBytes{64u * 1024u * 1024u};                // 64 MiB default (clamped 4..512 MiB)
    std::size_t   maxOpenFileHandles{32u};                                 // Bounded OS FD limit (clamped 8..128)
};

} // namespace Hes::Delta::Core
