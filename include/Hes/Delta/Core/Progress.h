#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace Hes::Delta::Core
{

struct Progress
{
    std::uint64_t bytesProcessed{0};
    std::uint64_t totalBytes{0};
    std::uint64_t filesProcessed{0};
    std::uint64_t totalFiles{0};
    std::string   currentRelativePath;
};

using ProgressCallback = std::function<void(const Progress&)>;

} // namespace Hes::Delta::Core
