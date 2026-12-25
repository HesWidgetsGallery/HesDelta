#include <Hes/Delta/Delta.h>

#include <Hes/Security/Hash/Hash.h>
#include <Hes/Security/Random/Random.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

using namespace Hes::Delta;
using namespace Hes::Delta::Core;
using namespace Hes::Delta::Format;
using namespace Hes::Delta::Safety;

namespace
{

class ScopedStressDir
{
public:
    ScopedStressDir()
    {
        auto rnd = Hes::Security::Random::generateHex(8);
        path     = std::filesystem::temp_directory_path() / ("hes_delta_stress_" + (rnd ? *rnd : "tmp"));
        std::filesystem::create_directories(path);
    }
    ~ScopedStressDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

void writeBytesTo(const std::filesystem::path& p, const std::vector<std::uint8_t>& data)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void writeTextTo(const std::filesystem::path& p, std::string_view text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::vector<std::uint8_t> readAllFileBytes(const std::filesystem::path& p)
{
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    const auto sz = ifs.tellg();
    if (sz <= 0) return {};
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
    ifs.seekg(0);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return buf;
}

std::vector<std::uint8_t> makePseudoRandomBytes(std::size_t sizeBytes, std::uint32_t seed)
{
    std::vector<std::uint8_t> out(sizeBytes);
    std::uint32_t x = 0x9E3779B9u ^ (seed * 0x85EBCA6Bu);
    for (std::size_t i = 0; i < sizeBytes; ++i)
    {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        out[i] = static_cast<std::uint8_t>(x & 0xFFu);
    }
    return out;
}

} // namespace

#if HES_DELTA_HAS_DIFF && HES_DELTA_HAS_PATCH && HES_DELTA_HAS_DIR_DIFF && HES_DELTA_HAS_LZMA2
TEST(Lzma2DeltaTest, DirectoryAndSingleFileRoundTripAndHighCompression)
{
    ScopedStressDir tmp;
    const auto      oldDir   = tmp.path / "lzma_old";
    const auto      newDir   = tmp.path / "lzma_new";
    const auto      outDir   = tmp.path / "lzma_out";
    const auto      dirPatch = tmp.path / "dir_lzma2.hdiff";

    auto binV1  = makePseudoRandomBytes(512u * 1024u, 701);
    auto shared = makePseudoRandomBytes(256u * 1024u, 702);
    writeBytesTo(oldDir / "Engine.dll", binV1);
    writeBytesTo(oldDir / "assets" / "ui_v1.pak", shared);
    writeTextTo(oldDir / "old.txt", "deprecated");

    std::vector<std::uint8_t> binV2 = binV1;
    binV2.insert(binV2.begin() + 100000, 2048u, std::uint8_t{0x3Cu});
    for (std::size_t i = 0; i < 512u; ++i) binV2[binV2.size() - 1024u + i] ^= 0x5Au;

    writeBytesTo(newDir / "Engine.dll", binV2);
    writeBytesTo(newDir / "assets" / "v2" / "ui_v2.pak", shared);
    writeTextTo(newDir / "notes.txt", "LZMA2 v0.3.0 release notes");

    // 1. Directory hdiff-dir-lzma2 round-trip
    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffDirLzma2;
    cOpts.oldPath             = oldDir;
    cOpts.newPath             = newDir;
    cOpts.outputPatchFilePath = dirPatch;
    cOpts.compressionLevel    = 5;
    cOpts.threadCount         = 2;
    auto genRes = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(genRes.has_value()) << genRes.error().message;
    EXPECT_EQ(genRes->format, PatchFormat::HDiffDirLzma2);
    EXPECT_LT(genRes->patchSizeBytes, genRes->newTotalBytes / 40u);

    auto info = PatchInspector::inspectFile(dirPatch);
    ASSERT_TRUE(info.has_value()) << info.error().message;
    EXPECT_EQ(info->format, PatchFormat::HDiffDirLzma2);
    EXPECT_EQ(info->compressPluginName, "lzma2");
    EXPECT_TRUE(info->isDirectoryPatch);

    Patch::ApplyOptions aOpts{};
    aOpts.expectedFormat         = PatchFormat::HDiffDirLzma2;
    aOpts.oldPath                = oldDir;
    aOpts.patchFilePath          = dirPatch;
    aOpts.outputPath             = outDir;
    aOpts.expectedPatchSha256    = genRes->patchSha256;
    aOpts.expectedBaseTreeHash   = genRes->baseTreeHash;
    aOpts.expectedTargetTreeHash = genRes->targetTreeHash;
    auto appRes = Patch::PatchApplier::apply(aOpts);
    ASSERT_TRUE(appRes.has_value()) << appRes.error().message;
    EXPECT_EQ(appRes->format, PatchFormat::HDiffDirLzma2);
    EXPECT_EQ(*appRes->computedTargetTreeHash, genRes->targetTreeHash);
    EXPECT_FALSE(std::filesystem::exists(outDir / "old.txt"));
    EXPECT_TRUE(std::filesystem::exists(outDir / "assets" / "v2" / "ui_v2.pak"));

    // 2. Single-file hdiff-file-lzma2 (both memory & stream diff modes)
    for (const bool streamMode : {false, true})
    {
        const auto filePatch = tmp.path / (streamMode ? "file_lzma2_stream.hdiff" : "file_lzma2_mem.hdiff");
        const auto fileOut   = tmp.path / (streamMode ? "Engine_stream.dll" : "Engine_mem.dll");

        Diff::CreateOptions fcOpts{};
        fcOpts.format              = PatchFormat::HDiffFileLzma2;
        fcOpts.oldPath             = oldDir / "Engine.dll";
        fcOpts.newPath             = newDir / "Engine.dll";
        fcOpts.outputPatchFilePath = filePatch;
        fcOpts.compressionLevel    = 5;
        fcOpts.useStreamDiff       = streamMode;
        auto fGen = Diff::PatchGenerator::create(fcOpts);
        ASSERT_TRUE(fGen.has_value()) << fGen.error().message;

        auto fInfo = PatchInspector::inspectFile(filePatch);
        ASSERT_TRUE(fInfo.has_value()) << fInfo.error().message;
        EXPECT_EQ(fInfo->format, PatchFormat::HDiffFileLzma2);
        EXPECT_EQ(fInfo->compressPluginName, "lzma2");

        Patch::ApplyOptions faOpts{};
        faOpts.expectedFormat         = PatchFormat::HDiffFileLzma2;
        faOpts.oldPath                = oldDir / "Engine.dll";
        faOpts.patchFilePath          = filePatch;
        faOpts.outputPath             = fileOut;
        faOpts.expectedPatchSha256    = fGen->patchSha256;
        faOpts.expectedBaseTreeHash   = fGen->baseTreeHash;
        faOpts.expectedTargetTreeHash = fGen->targetTreeHash;
        auto fApp = Patch::PatchApplier::apply(faOpts);
        ASSERT_TRUE(fApp.has_value()) << fApp.error().message;
        EXPECT_EQ(*fApp->computedTargetTreeHash, fGen->targetTreeHash);
    }
}

TEST(Lzma2DeltaTest, RejectsOversizedLzma2DictionaryBomb)
{
    ScopedStressDir tmp;
    const auto      oldFile   = tmp.path / "old.bin";
    const auto      newFile   = tmp.path / "new.bin";
    const auto      patchFile = tmp.path / "lzma2_seed.hdiff";

    writeBytesTo(oldFile, makePseudoRandomBytes(64u * 1024u, 801));
    writeBytesTo(newFile, makePseudoRandomBytes(64u * 1024u, 802));

    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffFileLzma2;
    cOpts.oldPath             = oldFile;
    cOpts.newPath             = newFile;
    cOpts.outputPatchFilePath = patchFile;
    cOpts.compressionLevel    = 3;
    cOpts.useStreamDiff       = true;
    auto gen = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(gen.has_value());

    // Locate compressed payload in single-compressed HDIFFSF20 header and tamper LZMA2 propByte to 40 (4 GiB dict!)
    auto raw = readAllFileBytes(patchFile);
    ASSERT_GT(raw.size(), 40u);
    // Advance past exact HDIFFSF20 header: "HDIFFSF20&lzma2\0" + 6 MSB-continuation varints
    // to locate the exact 1-byte LZMA2 dictionary property byte (diffDataPos).
    const std::string needle = "lzma2";
    auto it = std::search(raw.begin(), raw.end(), needle.begin(), needle.end());
    ASSERT_NE(it, raw.end());
    std::size_t pos = static_cast<std::size_t>(std::distance(raw.begin(), it)) + needle.size() + 1u;
    for (int varintIdx = 0; varintIdx < 6; ++varintIdx)
    {
        while (pos < raw.size() && (raw[pos] & 0x80u) != 0u) ++pos;
        ASSERT_LT(pos, raw.size());
        ++pos;
    }
    ASSERT_LT(pos, raw.size());

    // Tamper the exact LZMA2 propByte with 40 (4 GiB dictionary bomb) and 41 (invalid prop > 40)
    for (const std::uint8_t maliciousProp : {std::uint8_t{40u}, std::uint8_t{41u}})
    {
        auto bombed = raw;
        bombed[pos] = maliciousProp;
        const auto badPatch = tmp.path / ("bomb_" + std::to_string(maliciousProp) + ".hdiff");
        const auto badOut   = tmp.path / ("bomb_out_" + std::to_string(maliciousProp) + ".bin");
        writeBytesTo(badPatch, bombed);

        Patch::ApplyOptions aOpts{};
        aOpts.oldPath                    = oldFile;
        aOpts.patchFilePath              = badPatch;
        aOpts.outputPath                 = badOut;
        aOpts.limits.maxCacheMemoryBytes = 4u * 1024u * 1024u; // 4 MiB strict cap -> rejects 4 GiB dict!
        aOpts.expectedTargetTreeHash     = gen->targetTreeHash;
        auto res = Patch::PatchApplier::apply(aOpts);
        ASSERT_FALSE(res.has_value()) << "Malicious LZMA2 propByte=" << static_cast<int>(maliciousProp) << " was not rejected!";
        EXPECT_FALSE(std::filesystem::exists(badOut));
    }
}
#endif

#if HES_DELTA_HAS_DIFF && HES_DELTA_HAS_PATCH && HES_DELTA_HAS_DIR_DIFF && HES_DELTA_HAS_ZSTD
TEST(FuzzAndStressTest, MutatedCorpusAcrossFormatsNeverCrashesAndLeavesZeroStagingResidue)
{
    ScopedStressDir tmp;
    const auto      oldDir = tmp.path / "fuzz_old";
    const auto      newDir = tmp.path / "fuzz_new";

    writeBytesTo(oldDir / "a.bin", makePseudoRandomBytes(32u * 1024u, 111));
    writeBytesTo(oldDir / "sub" / "b.bin", makePseudoRandomBytes(16u * 1024u, 222));
    writeBytesTo(newDir / "a.bin", makePseudoRandomBytes(32u * 1024u, 113));
    writeBytesTo(newDir / "sub" / "b.bin", makePseudoRandomBytes(16u * 1024u, 224));

    const auto zstdDirPatch = tmp.path / "seed_dir_zstd.hdiff";
    const auto zstdFilePatch = tmp.path / "seed_file_zstd.hdiff";

    {
        Diff::CreateOptions c{};
        c.format              = PatchFormat::HDiffDirZstd;
        c.oldPath             = oldDir;
        c.newPath             = newDir;
        c.outputPatchFilePath = zstdDirPatch;
        c.compressionLevel    = 3;
        ASSERT_TRUE(Diff::PatchGenerator::create(c).has_value());
    }
    {
        Diff::CreateOptions c{};
        c.format              = PatchFormat::HDiffFileZstd;
        c.oldPath             = oldDir / "a.bin";
        c.newPath             = newDir / "a.bin";
        c.outputPatchFilePath = zstdFilePatch;
        c.compressionLevel    = 3;
        ASSERT_TRUE(Diff::PatchGenerator::create(c).has_value());
    }

    auto baseHashBefore = TreeHasher::compute(oldDir);
    ASSERT_TRUE(baseHashBefore.has_value());

    const auto seedDirBytes  = readAllFileBytes(zstdDirPatch);
    const auto seedFileBytes = readAllFileBytes(zstdFilePatch);
    ASSERT_FALSE(seedDirBytes.empty());
    ASSERT_FALSE(seedFileBytes.empty());

    // Deterministic XorShift32 PRNG for reproducible 240-case fuzz campaign
    std::uint32_t rng = 0xC0FFEE42u;
    auto nextRng = [&]() -> std::uint32_t {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    };

    const std::vector<std::vector<std::uint8_t>> seeds = {seedDirBytes, seedFileBytes};
    for (std::size_t sIdx = 0; sIdx < seeds.size(); ++sIdx)
    {
        const bool isDir = (sIdx == 0);
        const auto& seed = seeds[sIdx];

        for (int iter = 0; iter < 120; ++iter)
        {
            std::vector<std::uint8_t> mutated = seed;
            const int mode = iter % 6;
            if (mode == 0)
            {
                // Prefix truncation
                const std::size_t newLen = nextRng() % std::max<std::size_t>(1u, mutated.size());
                mutated.resize(newLen);
            }
            else if (mode == 1)
            {
                // Single-byte flip in header region (first 96 bytes)
                const std::size_t pos = nextRng() % std::min<std::size_t>(96u, mutated.size());
                mutated[pos] ^= static_cast<std::uint8_t>(1u << (nextRng() % 8u));
            }
            else if (mode == 2)
            {
                // Multi-byte corruption across payload
                for (int k = 0; k < 4; ++k)
                {
                    const std::size_t pos = nextRng() % mutated.size();
                    mutated[pos] ^= static_cast<std::uint8_t>(0xA5u ^ (nextRng() & 0xFFu));
                }
            }
            else if (mode == 3)
            {
                // Corrupted varint burst (0xFF bytes in header)
                const std::size_t start = nextRng() % std::min<std::size_t>(64u, mutated.size());
                const std::size_t span  = std::min<std::size_t>(8u, mutated.size() - start);
                for (std::size_t j = 0; j < span; ++j) mutated[start + j] = 0xFFu;
            }
            else if (mode == 4)
            {
                // Trailing garbage or zero-fill slice
                const std::size_t start = nextRng() % mutated.size();
                const std::size_t span  = std::min<std::size_t>(32u, mutated.size() - start);
                for (std::size_t j = 0; j < span; ++j) mutated[start + j] = 0x00u;
            }
            else
            {
                // Pure random garbage payload of varying length
                mutated = makePseudoRandomBytes(1u + (nextRng() % 512u), nextRng());
            }

            const auto fuzzFile = tmp.path / ("corpus_" + std::to_string(sIdx) + "_" + std::to_string(iter) + ".hdiff");
            const auto outPath  = tmp.path / ("corpus_out_" + std::to_string(sIdx) + "_" + std::to_string(iter));
            writeBytesTo(fuzzFile, mutated);

            ResourceLimits tight{};
            tight.maxOutputTotalBytes = 4ull * 1024ull * 1024ull;
            tight.maxSingleFileBytes  = 2ull * 1024ull * 1024ull;
            tight.maxFileCount        = 128u;
            tight.maxDirCount         = 64u;
            tight.maxCacheMemoryBytes = 4u * 1024u * 1024u;

            // 1. PatchInspector must NEVER crash
            (void)PatchInspector::inspectFile(fuzzFile, tight);

            // 2. PatchApplier must NEVER crash and on failure must leave zero residue
            Patch::ApplyOptions aOpts{};
            aOpts.oldPath                = isDir ? oldDir : (oldDir / "a.bin");
            aOpts.patchFilePath          = fuzzFile;
            aOpts.outputPath             = outPath;
            aOpts.limits                 = tight;
            aOpts.cleanupOutputOnFailure = true;
            auto res = Patch::PatchApplier::apply(aOpts);
            if (!res.has_value())
            {
                EXPECT_FALSE(std::filesystem::exists(outPath))
                    << "Leftover output at seed=" << sIdx << " iter=" << iter;
            }
            else
            {
                std::error_code ec;
                std::filesystem::remove_all(outPath, ec);
            }

            std::error_code rmEc;
            std::filesystem::remove(fuzzFile, rmEc);
        }
    }

    // Verify read-only base tree remained 100% byte-for-byte untouched!
    auto baseHashAfter = TreeHasher::compute(oldDir);
    ASSERT_TRUE(baseHashAfter.has_value());
    EXPECT_EQ(*baseHashAfter, *baseHashBefore);
}

TEST(FuzzAndStressTest, BoundedCacheBudgetAndConcurrentMidStreamCancellation)
{
    ScopedStressDir tmp;
    const auto      oldDir    = tmp.path / "big_old";
    const auto      newDir    = tmp.path / "big_new";
    const auto      outDir    = tmp.path / "big_out";
    const auto      patchFile = tmp.path / "big.hdiff";

    // Build a 12 MiB multi-file binary tree (3x larger than our 4 MiB cache budget!)
    for (int i = 0; i < 6; ++i)
    {
        auto b1 = makePseudoRandomBytes(2u * 1024u * 1024u, static_cast<std::uint32_t>(900 + i));
        writeBytesTo(oldDir / ("chunk_" + std::to_string(i) + ".bin"), b1);
        auto b2 = b1;
        for (std::size_t k = 0; k < 4096u; ++k) b2[(i * 10000u) + k] ^= 0x77u;
        writeBytesTo(newDir / ("chunk_" + std::to_string(i) + ".bin"), b2);
    }

    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffDirZstd;
    cOpts.oldPath             = oldDir;
    cOpts.newPath             = newDir;
    cOpts.outputPatchFilePath = patchFile;
    cOpts.compressionLevel    = 3;
    cOpts.useStreamDiff       = true;
    auto genRes = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(genRes.has_value()) << genRes.error().message;

    // 1. Apply 12 MiB tree under strict 4 MiB cache budget (3x smaller than payload)
    Patch::ApplyOptions aOpts{};
    aOpts.oldPath                    = oldDir;
    aOpts.patchFilePath              = patchFile;
    aOpts.outputPath                 = outDir;
    aOpts.expectedPatchSha256        = genRes->patchSha256;
    aOpts.expectedBaseTreeHash       = genRes->baseTreeHash;
    aOpts.expectedTargetTreeHash     = genRes->targetTreeHash;
    aOpts.limits.maxCacheMemoryBytes = 4u * 1024u * 1024u;
    auto appRes = Patch::PatchApplier::apply(aOpts);
    ASSERT_TRUE(appRes.has_value()) << appRes.error().message;
    EXPECT_EQ(*appRes->computedTargetTreeHash, genRes->targetTreeHash);

    // 2. Concurrent mid-stream cancellation via progress hook -> must cancel cleanly & clean up staging!
    const auto cancelOut = tmp.path / "big_cancel_out";
    std::stop_source stopSrc;
    Patch::ApplyOptions cancelOpts = aOpts;
    cancelOpts.outputPath          = cancelOut;
    cancelOpts.expectedBaseTreeHash.reset(); // Jump straight into patching
    auto cancelRes = Patch::PatchApplier::apply(
        cancelOpts,
        [&](const Progress&) { stopSrc.request_stop(); },
        stopSrc.get_token());
    if (!cancelRes.has_value())
    {
        EXPECT_EQ(cancelRes.error().code, ErrorCode::Cancelled);
        EXPECT_FALSE(std::filesystem::exists(cancelOut));
    }
}

TEST(LongPathTest, DeepNestedPathsWorkCleanlyAcrossTreeHashDiffAndPatch)
{
    ScopedStressDir tmp;
    const auto      oldDir    = tmp.path / "lp_old";
    const auto      newDir    = tmp.path / "lp_new";
    const auto      outDir    = tmp.path / "lp_out";
    const auto      patchFile = tmp.path / "lp.hdiff";

    // Build a deeply nested relative path (~220+ chars relative, >270 chars full path on Windows)
    const std::filesystem::path deepRel =
        std::filesystem::path("segment_alpha_0123456789") /
        "segment_bravo_0123456789" /
        "segment_charlie_0123456789" /
        "segment_delta_0123456789" /
        "segment_echo_0123456789" /
        "segment_foxtrot_0123456789" /
        "deep_payload_artifact.bin";

    std::error_code ec;
    std::filesystem::create_directories((oldDir / deepRel).parent_path(), ec);
    if (ec)
    {
        // Skip only if host filesystem policy restricts >260 chars in std::filesystem
        GTEST_SKIP() << "Host filesystem refused deep nested path creation: " << ec.message();
    }

    auto v1 = makePseudoRandomBytes(32u * 1024u, 333);
    auto v2 = v1;
    v2[1024] ^= 0xFFu;
    writeBytesTo(oldDir / deepRel, v1);
    writeBytesTo(newDir / deepRel, v2);

    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffDirZstd;
    cOpts.oldPath             = oldDir;
    cOpts.newPath             = newDir;
    cOpts.outputPatchFilePath = patchFile;
    auto gen = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(gen.has_value()) << gen.error().message;

    Patch::ApplyOptions aOpts{};
    aOpts.oldPath                = oldDir;
    aOpts.patchFilePath          = patchFile;
    aOpts.outputPath             = outDir;
    aOpts.expectedBaseTreeHash   = gen->baseTreeHash;
    aOpts.expectedTargetTreeHash = gen->targetTreeHash;
    auto app = Patch::PatchApplier::apply(aOpts);
    ASSERT_TRUE(app.has_value()) << app.error().message;
    EXPECT_EQ(*app->computedTargetTreeHash, gen->targetTreeHash);
}
#endif
