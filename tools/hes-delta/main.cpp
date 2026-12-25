#include <Hes/Delta/Delta.h>

#include <Hes/Security/Hash/Digest.h>

#include <atomic>
#include <csignal>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace
{

std::stop_source g_stopSource;

void onSignal(int)
{
    g_stopSource.request_stop();
}

int exitCodeForError(const Hes::Delta::Error& err) noexcept
{
    switch (err.category)
    {
    case Hes::Delta::ErrorCategory::None:              return 0;
    case Hes::Delta::ErrorCategory::Usage:             return 2;
    case Hes::Delta::ErrorCategory::InputMismatch:     return 3;
    case Hes::Delta::ErrorCategory::SecurityViolation: return 4;
    case Hes::Delta::ErrorCategory::ResourceOrIo:      return 5;
    case Hes::Delta::ErrorCategory::Cancelled:         return 130;
    }
    return 5;
}

std::string jsonEscape(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (const char c : s)
    {
        switch (c)
        {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:   out.push_back(c); break;
        }
    }
    return out;
}

std::string pathUtf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void printUsage()
{
    std::cerr
        << "hes-delta v" << Hes::Delta::versionString() << " (HesOrg Binary & Directory Delta Engine)\n\n"
        << "Usage:\n"
        << "  hes-delta diff      --old <path> --new <path> --out <file.hdiff>\n"
        << "                      [--format hdiff-dir-zstd|hdiff-dir-raw|hdiff-dir-lzma2|hdiff-file-zstd|hdiff-file-raw|hdiff-file-lzma2]\n"
        << "                      [--level 1..19] [--threads N] [--stream] [--exclude <prefix>...] [--json]\n"
        << "  hes-delta patch     --old <path> --patch <file.hdiff> --out <emptyDirOrNewFile>\n"
        << "                      [--expected-format <fmt>] [--expected-patch-sha256 <hex>]\n"
        << "                      [--expected-base-hash <hex>] [--expected-target-hash <hex>]\n"
        << "                      [--max-cache-mb 64] [--max-output-bytes N] [--overwrite] [--json]\n"
        << "  hes-delta inspect   --patch <file.hdiff> [--max-output-bytes N] [--json]\n"
        << "  hes-delta tree-hash --dir <path> [--algo sha256|blake3] [--exclude <prefix>...] [--json]\n";
}

} // namespace

int main(int argc, char** argv)
{
    Hes::Delta::Detail::requireMatchingFeatureSetSymbol();
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    if (argc < 2)
    {
        printUsage();
        return 2;
    }

    const std::string_view cmd = argv[1];
    std::filesystem::path  oldPath;
    std::filesystem::path  newPath;
    std::filesystem::path  outPath;
    std::filesystem::path  patchPath;
    std::filesystem::path  dirPath;
    std::string            formatStr        = "hdiff-dir-zstd";
    std::string            expectedFmtStr;
    std::string            expectedPatchSha;
    std::string            expectedBaseHash;
    std::string            expectedTargetHash;
    std::string            algoStr          = "sha256";
    int                    level            = 10;
    std::size_t            threads          = 0;
    std::size_t            maxCacheMb       = 64;
    std::uint64_t          maxOutputBytes   = 0;
    bool                   streamDiff       = false;
    bool                   overwrite        = false;
    bool                   asJson           = false;
    std::vector<std::string> excludes;

    for (int i = 2; i < argc; ++i)
    {
        const std::string_view a = argv[i];
        auto needVal = [&](std::string_view flag) -> const char* {
            if (i + 1 >= argc)
            {
                std::cerr << "Missing value for " << flag << "\n";
                return nullptr;
            }
            return argv[++i];
        };

        if (a == "--old") { if (auto* v = needVal(a)) oldPath = v; else return 2; }
        else if (a == "--new") { if (auto* v = needVal(a)) newPath = v; else return 2; }
        else if (a == "--out") { if (auto* v = needVal(a)) outPath = v; else return 2; }
        else if (a == "--patch") { if (auto* v = needVal(a)) patchPath = v; else return 2; }
        else if (a == "--dir") { if (auto* v = needVal(a)) dirPath = v; else return 2; }
        else if (a == "--format") { if (auto* v = needVal(a)) formatStr = v; else return 2; }
        else if (a == "--expected-format") { if (auto* v = needVal(a)) expectedFmtStr = v; else return 2; }
        else if (a == "--expected-patch-sha256") { if (auto* v = needVal(a)) expectedPatchSha = v; else return 2; }
        else if (a == "--expected-base-hash") { if (auto* v = needVal(a)) expectedBaseHash = v; else return 2; }
        else if (a == "--expected-target-hash") { if (auto* v = needVal(a)) expectedTargetHash = v; else return 2; }
        else if (a == "--algo") { if (auto* v = needVal(a)) algoStr = v; else return 2; }
        else if (a == "--level") { if (auto* v = needVal(a)) level = std::stoi(v); else return 2; }
        else if (a == "--threads") { if (auto* v = needVal(a)) threads = static_cast<std::size_t>(std::stoull(v)); else return 2; }
        else if (a == "--max-cache-mb") { if (auto* v = needVal(a)) maxCacheMb = static_cast<std::size_t>(std::stoull(v)); else return 2; }
        else if (a == "--max-output-bytes") { if (auto* v = needVal(a)) maxOutputBytes = std::stoull(v); else return 2; }
        else if (a == "--exclude") { if (auto* v = needVal(a)) excludes.emplace_back(v); else return 2; }
        else if (a == "--stream") { streamDiff = true; }
        else if (a == "--overwrite") { overwrite = true; }
        else if (a == "--json") { asJson = true; }
        else if (a == "--help" || a == "-h") { printUsage(); return 0; }
        else
        {
            std::cerr << "Unknown option: " << a << "\n";
            return 2;
        }
    }

    auto printError = [&](const Hes::Delta::Error& err) {
        std::cerr << "Error [" << Hes::Delta::errorCategoryName(err.category)
                  << "/" << Hes::Delta::errorCodeName(err.code) << "]: "
                  << err.message << "\n";
        return exitCodeForError(err);
    };

    if (cmd == "tree-hash")
    {
        if (dirPath.empty()) { printUsage(); return 2; }
        Hes::Delta::Safety::TreeHashOptions opts{};
        opts.excludeRelativePrefixes = excludes;
        if (algoStr == "sha256")      opts.algorithm = Hes::Security::Hash::Algorithm::SHA256;
        else if (algoStr == "blake3") opts.algorithm = Hes::Security::Hash::Algorithm::BLAKE3;
        else
        {
            std::cerr << "Unsupported algorithm: " << algoStr << " (expected sha256 or blake3)\n";
            return 2;
        }

        auto res = Hes::Delta::Safety::TreeHasher::compute(dirPath, opts, g_stopSource.get_token());
        if (!res) return printError(res.error());
        const std::string hex = res->toHex(false);
        if (asJson)
        {
            std::cout << "{\n"
                      << "  \"spec\": \"TreeHash-v1\",\n"
                      << "  \"algorithm\": \"" << algoStr << "\",\n"
                      << "  \"digest\": \"" << hex << "\"\n"
                      << "}\n";
        }
        else
        {
            std::cout << hex << "\n";
        }
        return 0;
    }

    if (cmd == "inspect")
    {
        if (patchPath.empty()) { printUsage(); return 2; }
        Hes::Delta::Core::ResourceLimits limits{};
        if (maxOutputBytes > 0) limits.maxOutputTotalBytes = maxOutputBytes;

        auto res = Hes::Delta::Format::PatchInspector::inspectFile(patchPath, limits);
        if (!res) return printError(res.error());

        if (asJson)
        {
            std::cout << "{\n"
                      << "  \"format\": \"" << Hes::Delta::Format::toString(res->format) << "\",\n"
                      << "  \"isDirectoryPatch\": " << (res->isDirectoryPatch ? "true" : "false") << ",\n"
                      << "  \"patchFileSizeBytes\": " << res->patchFileSizeBytes << ",\n"
                      << "  \"expectedOldTotalBytes\": " << res->expectedOldTotalBytes << ",\n"
                      << "  \"expectedNewTotalBytes\": " << res->expectedNewTotalBytes << ",\n"
                      << "  \"newFileCount\": " << res->newFileCount << ",\n"
                      << "  \"newDirCount\": " << res->newDirCount << ",\n"
                      << "  \"compressPluginName\": \"" << jsonEscape(res->compressPluginName) << "\"\n"
                      << "}\n";
        }
        else
        {
            std::cout << "Format:                " << Hes::Delta::Format::toString(res->format) << "\n"
                      << "Patch Size:            " << res->patchFileSizeBytes << " bytes\n"
                      << "Expected Old Total:    " << res->expectedOldTotalBytes << " bytes\n"
                      << "Expected New Total:    " << res->expectedNewTotalBytes << " bytes\n"
                      << "Target Files / Dirs:   " << res->newFileCount << " / " << res->newDirCount << "\n"
                      << "Compression Plugin:    " << (res->compressPluginName.empty() ? "raw" : res->compressPluginName) << "\n";
        }
        return 0;
    }

    if (cmd == "diff")
    {
        if (oldPath.empty() || newPath.empty() || outPath.empty()) { printUsage(); return 2; }
        auto fmt = Hes::Delta::Format::parsePatchFormat(formatStr);
        if (!fmt) return printError(fmt.error());

        Hes::Delta::Diff::CreateOptions opts{};
        opts.format                  = *fmt;
        opts.oldPath                 = oldPath;
        opts.newPath                 = newPath;
        opts.outputPatchFilePath     = outPath;
        opts.excludeRelativePrefixes = excludes;
        opts.compressionLevel        = level;
        opts.threadCount             = threads;
        opts.useStreamDiff           = streamDiff;
        opts.overwriteOutput         = true;

        auto res = Hes::Delta::Diff::PatchGenerator::create(opts, {}, g_stopSource.get_token());
        if (!res) return printError(res.error());

        if (asJson)
        {
            std::cout << "{\n"
                      << "  \"format\": \"" << Hes::Delta::Format::toString(res->format) << "\",\n"
                      << "  \"patchFile\": \"" << jsonEscape(pathUtf8(res->patchFilePath)) << "\",\n"
                      << "  \"patchSizeBytes\": " << res->patchSizeBytes << ",\n"
                      << "  \"patchSha256\": \"" << res->patchSha256.toHex(false) << "\",\n"
                      << "  \"baseTreeHash\": \"" << res->baseTreeHash.toHex(false) << "\",\n"
                      << "  \"targetTreeHash\": \"" << res->targetTreeHash.toHex(false) << "\",\n"
                      << "  \"oldTotalBytes\": " << res->oldTotalBytes << ",\n"
                      << "  \"newTotalBytes\": " << res->newTotalBytes << ",\n"
                      << "  \"elapsedMs\": " << res->elapsed.count() << "\n"
                      << "}\n";
        }
        else
        {
            const double pct = (res->newTotalBytes > 0)
                                   ? (100.0 * static_cast<double>(res->patchSizeBytes) / static_cast<double>(res->newTotalBytes))
                                   : 0.0;
            std::cout << "Created patch: " << pathUtf8(res->patchFilePath) << "\n"
                      << "  format:         " << Hes::Delta::Format::toString(res->format) << "\n"
                      << "  patchSizeBytes: " << res->patchSizeBytes
                      << " (" << std::fixed << std::setprecision(2) << pct << "% of " << res->newTotalBytes << " B)\n"
                      << "  patchSha256:    " << res->patchSha256.toHex(false) << "\n"
                      << "  baseTreeHash:   " << res->baseTreeHash.toHex(false) << "\n"
                      << "  targetTreeHash: " << res->targetTreeHash.toHex(false) << "\n"
                      << "  elapsedMs:      " << res->elapsed.count() << "\n";
        }
        return 0;
    }

    if (cmd == "patch")
    {
        if (oldPath.empty() || patchPath.empty() || outPath.empty()) { printUsage(); return 2; }

        Hes::Delta::Patch::ApplyOptions opts{};
        opts.oldPath                 = oldPath;
        opts.patchFilePath           = patchPath;
        opts.outputPath              = outPath;
        opts.excludeRelativePrefixes = excludes;
        opts.overwriteOutputFile     = overwrite;
        opts.limits.maxCacheMemoryBytes = maxCacheMb * 1024u * 1024u;
        if (maxOutputBytes > 0) opts.limits.maxOutputTotalBytes = maxOutputBytes;

        if (!expectedFmtStr.empty())
        {
            auto fmt = Hes::Delta::Format::parsePatchFormat(expectedFmtStr);
            if (!fmt) return printError(fmt.error());
            opts.expectedFormat = *fmt;
        }
        if (!expectedPatchSha.empty())
        {
            auto d = Hes::Security::Hash::Digest::fromHex(Hes::Security::Hash::Algorithm::SHA256, expectedPatchSha);
            if (!d) { std::cerr << "Invalid --expected-patch-sha256\n"; return 2; }
            opts.expectedPatchSha256 = std::move(*d);
        }
        if (!expectedBaseHash.empty())
        {
            auto d = Hes::Security::Hash::Digest::fromHex(Hes::Security::Hash::Algorithm::SHA256, expectedBaseHash);
            if (!d) { std::cerr << "Invalid --expected-base-hash\n"; return 2; }
            opts.expectedBaseTreeHash = std::move(*d);
        }
        if (!expectedTargetHash.empty())
        {
            auto d = Hes::Security::Hash::Digest::fromHex(Hes::Security::Hash::Algorithm::SHA256, expectedTargetHash);
            if (!d) { std::cerr << "Invalid --expected-target-hash\n"; return 2; }
            opts.expectedTargetTreeHash = std::move(*d);
        }

        auto res = Hes::Delta::Patch::PatchApplier::apply(opts, {}, g_stopSource.get_token());
        if (!res) return printError(res.error());

        if (asJson)
        {
            std::cout << "{\n"
                      << "  \"format\": \"" << Hes::Delta::Format::toString(res->format) << "\",\n"
                      << "  \"bytesWritten\": " << res->bytesWritten << ",\n"
                      << "  \"filesWritten\": " << res->filesWritten << ",\n"
                      << "  \"computedTargetTreeHash\": \""
                      << (res->computedTargetTreeHash ? res->computedTargetTreeHash->toHex(false) : std::string{}) << "\",\n"
                      << "  \"elapsedMs\": " << res->elapsed.count() << "\n"
                      << "}\n";
        }
        else
        {
            std::cout << "Applied patch successfully (" << Hes::Delta::Format::toString(res->format) << ")\n"
                      << "  bytesWritten: " << res->bytesWritten << "\n"
                      << "  filesWritten: " << res->filesWritten << "\n"
                      << "  targetHash:   " << (res->computedTargetTreeHash ? res->computedTargetTreeHash->toHex(false) : "") << "\n"
                      << "  elapsedMs:    " << res->elapsed.count() << "\n";
        }
        return 0;
    }

    printUsage();
    return 2;
}
