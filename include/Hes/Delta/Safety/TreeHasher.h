#pragma once

#include <Hes/Delta/Core/Result.h>
#include <Hes/Delta/Global.h>

#include <Hes/Security/Hash/Algorithm.h>
#include <Hes/Security/Hash/Digest.h>

#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace Hes::Delta::Safety
{

struct TreeHashOptions
{
    Hes::Security::Hash::Algorithm algorithm{Hes::Security::Hash::Algorithm::SHA256};
    std::vector<std::string>       excludeRelativePrefixes;
    bool                           rejectSymlinks{true};
};

// Authoritative deterministic TreeHash-v1 directory digest (Docs/02 §4), 100% bit-identical
// with HesUpdater::Engine::TreeHasher:
//   0x46 0x00 exact_utf8_relative_path 0x00 ascii_decimal_size 0x00 lowercase_hex_digest 0x0A
// sorted by original exact UTF-8 unsigned byte order after case-folding conflict detection.
class HES_DELTA_API TreeHasher
{
public:
    [[nodiscard]] static Result<Hes::Security::Hash::Digest> compute(
        const std::filesystem::path& rootDir,
        const TreeHashOptions& options = {},
        std::stop_token stopToken = {}) noexcept;
};

} // namespace Hes::Delta::Safety
