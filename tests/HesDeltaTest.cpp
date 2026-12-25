#include <Hes/Delta/Delta.h>

#include <Hes/Security/Hash/Hash.h>
#include <Hes/Security/Random/Random.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#include <sys/wait.h>
#endif

using namespace Hes::Delta;
using namespace Hes::Delta::Core;
using namespace Hes::Delta::Format;
using namespace Hes::Delta::Safety;

namespace
{

class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        auto rnd = Hes::Security::Random::generateHex(8);
        path     = std::filesystem::temp_directory_path() / ("hes_delta_test_" + (rnd ? *rnd : "tmp"));
        std::filesystem::create_directories(path);
    }
    ~ScopedTempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

void writeBytes(const std::filesystem::path& p, const std::vector<std::uint8_t>& data)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

void writeText(const std::filesystem::path& p, std::string_view text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::vector<std::uint8_t> makeRealisticBinary(std::size_t sizeBytes, std::uint32_t seed)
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

TEST(CoreAndVersionTest, VersionAndFeatureSetHashGate)
{
    Detail::requireMatchingFeatureSetSymbol();
    EXPECT_EQ(versionMajor(), 1u);
    EXPECT_EQ(versionMinor(), 0u);
    EXPECT_EQ(versionString(), "1.0.0");
    EXPECT_NE(featureSetHash(), 0ull);
    EXPECT_EQ(featureSetHash(), HES_DELTA_FEATURE_SET_HASH);

    EXPECT_EQ(toString(PatchFormat::HDiffDirZstd), "hdiff-dir-zstd");
    EXPECT_EQ(toString(PatchFormat::HDiffDirLzma2), "hdiff-dir-lzma2");
    EXPECT_EQ(toString(PatchFormat::HDiffFileRaw), "hdiff-file-raw");
    auto parsed = parsePatchFormat("hdiff-dir-zstd");
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, PatchFormat::HDiffDirZstd);
    EXPECT_FALSE(parsePatchFormat("zip").has_value());
}

TEST(PathSanitizerTest, BlocksTraversalReservedNamesAdsAndCaseCollisions)
{
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "hes_delta_safe_root";

    auto ok = PathSanitizer::resolveSafeChildPath(root, "bin/App.exe");
    ASSERT_TRUE(ok.has_value());
    EXPECT_EQ(ok->relativePosix, "bin/App.exe");

    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "../escape.exe").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "a/../../escape.exe").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "/etc/passwd").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "C:/Windows/cmd.exe").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "\\\\srv\\share\\x").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "foo:ads.txt").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "NUL").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "dir/CON.txt").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "dir/COM1.dll").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "dir/trailing.").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "dir/trailing ").has_value());
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, "a//b").has_value());

    std::string withNul = "a";
    withNul.push_back('\0');
    withNul += "b";
    EXPECT_FALSE(PathSanitizer::resolveSafeChildPath(root, withNul).has_value());

    ResourceLimits shallow{};
    shallow.maxPathDepth = 2;
    EXPECT_TRUE(PathSanitizer::resolveSafeChildPath(root, "a/b", shallow).has_value());
    auto tooDeep = PathSanitizer::resolveSafeChildPath(root, "a/b/c", shallow);
    ASSERT_FALSE(tooDeep.has_value());
    EXPECT_EQ(tooDeep.error().code, ErrorCode::ResourceLimitExceeded);

    CaseConflictTracker tracker;
    ASSERT_TRUE(tracker.registerPath("Bin/App.dll", CaseConflictTracker::EntryKind::File).has_value());
    auto collision = tracker.registerPath("bin/app.dll", CaseConflictTracker::EntryKind::File);
    ASSERT_FALSE(collision.has_value());
    EXPECT_EQ(collision.error().code, ErrorCode::CaseConflictPath);
    EXPECT_EQ(collision.error().category, ErrorCategory::SecurityViolation);

    auto dirConflict = tracker.registerPath("Bin/App.dll/child.txt", CaseConflictTracker::EntryKind::File);
    ASSERT_FALSE(dirConflict.has_value());
    EXPECT_EQ(dirConflict.error().code, ErrorCode::CaseConflictPath);
}

TEST(TreeHasherTest, FixedVectorsBitIdenticalWithHesUpdaterAndExcludes)
{
    ScopedTempDir tmp;

    // Vector 1: Empty directory => SHA-256 of empty stream
    auto hEmpty = TreeHasher::compute(tmp.path);
    ASSERT_TRUE(hEmpty.has_value());
    EXPECT_EQ(hEmpty->toHex(false), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    // Vector 2: Empty subdirectory must NOT affect TreeHash-v1
    std::filesystem::create_directories(tmp.path / "empty_sub" / "nested");
    auto hWithEmpty = TreeHasher::compute(tmp.path);
    ASSERT_TRUE(hWithEmpty.has_value());
    EXPECT_EQ(hWithEmpty->toHex(false), hEmpty->toHex(false));

    // Vector 3 & 4: 0-byte file + mixed-case exact unsigned UTF-8 byte order ('F'=0x46 < 'a'=0x61)
    writeText(tmp.path / "alpha.bin", "hello");
    writeText(tmp.path / "FileB.bin", "");

    auto actual = TreeHasher::compute(tmp.path);
    ASSERT_TRUE(actual.has_value());

    const std::string shaEmpty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    const std::string shaHello = "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824";

    std::string expectedStream;
    expectedStream.push_back(0x46); expectedStream.push_back(0x00);
    expectedStream += "FileB.bin";
    expectedStream.push_back(0x00);
    expectedStream += "0";
    expectedStream.push_back(0x00);
    expectedStream += shaEmpty;
    expectedStream.push_back(0x0A);

    expectedStream.push_back(0x46); expectedStream.push_back(0x00);
    expectedStream += "alpha.bin";
    expectedStream.push_back(0x00);
    expectedStream += "5";
    expectedStream.push_back(0x00);
    expectedStream += shaHello;
    expectedStream.push_back(0x0A);

    auto expected = Hes::Security::Hash::compute(
        Hes::Security::Hash::Algorithm::SHA256,
        Hes::Security::asBytes(expectedStream));
    ASSERT_TRUE(expected.has_value());
    EXPECT_EQ(actual->toHex(false), expected->toHex(false));

    // Verify excludeRelativePrefixes ignores excluded subtree
    writeText(tmp.path / "cache" / "ignored.dat", "transient");
    TreeHashOptions exOpts{};
    exOpts.excludeRelativePrefixes = {"cache"};
    auto hExcluded = TreeHasher::compute(tmp.path, exOpts);
    ASSERT_TRUE(hExcluded.has_value());
    EXPECT_EQ(hExcluded->toHex(false), expected->toHex(false));

    // Verify BLAKE3 TreeHash option works cleanly
    TreeHashOptions b3Opts{};
    b3Opts.algorithm = Hes::Security::Hash::Algorithm::BLAKE3;
    auto hB3 = TreeHasher::compute(tmp.path, b3Opts);
    ASSERT_TRUE(hB3.has_value());
    EXPECT_EQ(hB3->toHex(false).size(), 64u);
}

#if HES_DELTA_HAS_DIFF && HES_DELTA_HAS_PATCH && HES_DELTA_HAS_DIR_DIFF
TEST(DirectoryDeltaTest, HDiffDirZstdAndRawRoundTripRenameMoveAndHighCompression)
{
    ScopedTempDir tmp;
    const auto    oldDir = tmp.path / "v1.0.0";
    const auto    newDir = tmp.path / "v1.1.0";

    auto appBinV1 = makeRealisticBinary(768u * 1024u, 101);
    auto coreDll  = makeRealisticBinary(512u * 1024u, 202);
    auto assetPak = makeRealisticBinary(256u * 1024u, 303);

    writeBytes(oldDir / "Studio.exe", appBinV1);
    writeBytes(oldDir / "Core.dll", coreDll);
    writeBytes(oldDir / "assets" / "old.pak", assetPak);
    writeText(oldDir / "removed.txt", "gone in v1.1.0");
    std::filesystem::create_directories(oldDir / "empty_old");

    // Insert 4 KiB into Studio.exe + tweak 1 KiB at tail, rename assetPak, add new file & empty dir
    std::vector<std::uint8_t> appBinV2;
    appBinV2.reserve(appBinV1.size() + 4096u);
    appBinV2.insert(appBinV2.end(), appBinV1.begin(), appBinV1.begin() + 300000);
    auto inserted = makeRealisticBinary(4096u, 999);
    appBinV2.insert(appBinV2.end(), inserted.begin(), inserted.end());
    appBinV2.insert(appBinV2.end(), appBinV1.begin() + 300000, appBinV1.end());
    for (std::size_t i = 0; i < 1024u; ++i) appBinV2[appBinV2.size() - 2048u + i] ^= 0x5Au;

    writeBytes(newDir / "Studio.exe", appBinV2);
    writeBytes(newDir / "Core.dll", coreDll);
    writeBytes(newDir / "assets" / "v2" / "renamed.pak", assetPak);
    writeText(newDir / "release_notes.txt", "HDiffPatch + Zstd directory delta!");
    std::filesystem::create_directories(newDir / "empty_new");

    for (const PatchFormat fmt : {PatchFormat::HDiffDirZstd, PatchFormat::HDiffDirRaw})
    {
        const std::string tag = std::string(toString(fmt));
        const auto patchFile  = tmp.path / (tag + ".hdiff");
        const auto stagingDir = tmp.path / ("out_" + tag);

        Diff::CreateOptions cOpts{};
        cOpts.format              = fmt;
        cOpts.oldPath             = oldDir;
        cOpts.newPath             = newDir;
        cOpts.outputPatchFilePath = patchFile;
        cOpts.compressionLevel    = 6;

        auto genRes = Diff::PatchGenerator::create(cOpts);
        ASSERT_TRUE(genRes.has_value()) << tag << ": " << genRes.error().message;
        EXPECT_EQ(genRes->format, fmt);
        // Real HDiffPatch binary diff must shrink ~1.5 MiB payload to < 5% (< 75 KiB)!
        EXPECT_LT(genRes->patchSizeBytes, genRes->newTotalBytes / 20u) << tag;

        // Zero-extraction header inspection
        auto info = PatchInspector::inspectFile(patchFile);
        ASSERT_TRUE(info.has_value()) << tag << ": " << info.error().message;
        EXPECT_EQ(info->format, fmt);
        EXPECT_TRUE(info->isDirectoryPatch);
        EXPECT_EQ(info->expectedNewTotalBytes, genRes->newTotalBytes);
        EXPECT_EQ(info->newFileCount, 4u);

        // Apply patch into fresh staging dir with full integrity verification & progress callback
        std::atomic<int> progressCalls{0};
        Patch::ApplyOptions aOpts{};
        aOpts.expectedFormat         = fmt;
        aOpts.oldPath                = oldDir;
        aOpts.patchFilePath          = patchFile;
        aOpts.outputPath             = stagingDir;
        aOpts.expectedPatchSha256    = genRes->patchSha256;
        aOpts.expectedBaseTreeHash   = genRes->baseTreeHash;
        aOpts.expectedTargetTreeHash = genRes->targetTreeHash;

        auto appRes = Patch::PatchApplier::apply(
            aOpts,
            [&](const Progress&) { progressCalls.fetch_add(1, std::memory_order_relaxed); });
        ASSERT_TRUE(appRes.has_value()) << tag << ": " << appRes.error().message;
        ASSERT_TRUE(appRes->computedTargetTreeHash.has_value());
        EXPECT_EQ(*appRes->computedTargetTreeHash, genRes->targetTreeHash);
        EXPECT_TRUE(std::filesystem::is_directory(stagingDir / "empty_new"));
        EXPECT_FALSE(std::filesystem::exists(stagingDir / "removed.txt"));
        EXPECT_TRUE(std::filesystem::is_regular_file(stagingDir / "assets" / "v2" / "renamed.pak"));

        // Confirm read-only oldDir remained 100% unmodified
        auto oldCheck = TreeHasher::compute(oldDir);
        ASSERT_TRUE(oldCheck.has_value());
        EXPECT_EQ(*oldCheck, genRes->baseTreeHash);
    }
}

TEST(SingleFileDeltaTest, HDiffFileZstdAndRawIncludingStreamMode)
{
    ScopedTempDir tmp;
    const auto    oldFile = tmp.path / "old.bin";
    const auto    newFile = tmp.path / "new.bin";

    auto v1 = makeRealisticBinary(512u * 1024u, 42);
    auto v2 = v1;
    for (std::size_t i = 0; i < 2048u; ++i) v2[100000 + i] ^= 0x33u;
    writeBytes(oldFile, v1);
    writeBytes(newFile, v2);

    for (const bool streamMode : {false, true})
    {
        for (const PatchFormat fmt : {PatchFormat::HDiffFileZstd, PatchFormat::HDiffFileRaw})
        {
            const std::string tag = std::string(toString(fmt)) + (streamMode ? "_stream" : "_mem");
            const auto patchFile  = tmp.path / (tag + ".hdiff");
            const auto outFile    = tmp.path / (tag + "_out.bin");

            Diff::CreateOptions cOpts{};
            cOpts.format              = fmt;
            cOpts.oldPath             = oldFile;
            cOpts.newPath             = newFile;
            cOpts.outputPatchFilePath = patchFile;
            cOpts.useStreamDiff       = streamMode;
            auto genRes = Diff::PatchGenerator::create(cOpts);
            ASSERT_TRUE(genRes.has_value()) << tag << ": " << genRes.error().message;
            EXPECT_LT(genRes->patchSizeBytes, v2.size() / 10u);

            auto info = PatchInspector::inspectFile(patchFile);
            ASSERT_TRUE(info.has_value());
            EXPECT_EQ(info->format, fmt);
            EXPECT_FALSE(info->isDirectoryPatch);
            EXPECT_EQ(info->expectedNewTotalBytes, v2.size());

            Patch::ApplyOptions aOpts{};
            aOpts.expectedFormat         = fmt;
            aOpts.oldPath                = oldFile;
            aOpts.patchFilePath          = patchFile;
            aOpts.outputPath             = outFile;
            aOpts.expectedPatchSha256    = genRes->patchSha256;
            aOpts.expectedBaseTreeHash   = genRes->baseTreeHash;
            aOpts.expectedTargetTreeHash = genRes->targetTreeHash;

            auto appRes = Patch::PatchApplier::apply(aOpts);
            ASSERT_TRUE(appRes.has_value()) << tag << ": " << appRes.error().message;
            EXPECT_EQ(appRes->bytesWritten, v2.size());
            EXPECT_EQ(*appRes->computedTargetTreeHash, genRes->targetTreeHash);
        }
    }
}

TEST(SecurityAndErrorHandlingTest, LimitsMismatchesFuzzCorruptionAndCancellation)
{
    ScopedTempDir tmp;
    const auto    oldDir    = tmp.path / "old";
    const auto    newDir    = tmp.path / "new";
    const auto    patchFile = tmp.path / "delta.hdiff";

    writeBytes(oldDir / "App.exe", makeRealisticBinary(64u * 1024u, 1));
    writeBytes(newDir / "App.exe", makeRealisticBinary(64u * 1024u, 2));

    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffDirZstd;
    cOpts.oldPath             = oldDir;
    cOpts.newPath             = newDir;
    cOpts.outputPatchFilePath = patchFile;
    auto genRes = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(genRes.has_value());

    // 1. FormatMismatch
    {
        Patch::ApplyOptions opts{};
        opts.expectedFormat = PatchFormat::HDiffDirRaw;
        opts.oldPath        = oldDir;
        opts.patchFilePath  = patchFile;
        opts.outputPath     = tmp.path / "out_fmt";
        auto r = Patch::PatchApplier::apply(opts);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::FormatMismatch);
    }

    // 2. OutputNotEmpty (refuses non-empty output directory)
    {
        const auto nonEmpty = tmp.path / "nonempty";
        writeText(nonEmpty / "existing.txt", "keep");
        Patch::ApplyOptions opts{};
        opts.oldPath       = oldDir;
        opts.patchFilePath = patchFile;
        opts.outputPath    = nonEmpty;
        auto r = Patch::PatchApplier::apply(opts);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::OutputNotEmpty);
    }

    // 3. Patch bomb guard (maxOutputTotalBytes exceeded)
    {
        ResourceLimits tiny{};
        tiny.maxOutputTotalBytes = 1024u;
        auto r = PatchInspector::inspectFile(patchFile, tiny);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::ResourceLimitExceeded);
        EXPECT_EQ(r.error().category, ErrorCategory::SecurityViolation);
    }

    // 4. PatchSha256Mismatch
    {
        Patch::ApplyOptions opts{};
        opts.oldPath             = oldDir;
        opts.patchFilePath       = patchFile;
        opts.outputPath          = tmp.path / "out_badsha";
        opts.expectedPatchSha256 = *Hes::Security::Hash::Digest::fromHex(
            Hes::Security::Hash::Algorithm::SHA256, std::string(64, '0'));
        auto r = Patch::PatchApplier::apply(opts);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::PatchSha256Mismatch);
        EXPECT_EQ(r.error().category, ErrorCategory::InputMismatch);
    }

    // 5. TargetTreeHashMismatch -> SecurityViolation + automatic output cleanup!
    {
        const auto outBadTarget = tmp.path / "out_badtarget";
        Patch::ApplyOptions opts{};
        opts.oldPath                = oldDir;
        opts.patchFilePath          = patchFile;
        opts.outputPath             = outBadTarget;
        opts.expectedTargetTreeHash = *Hes::Security::Hash::Digest::fromHex(
            Hes::Security::Hash::Algorithm::SHA256, std::string(64, 'f'));
        auto r = Patch::PatchApplier::apply(opts);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::TargetTreeHashMismatch);
        EXPECT_EQ(r.error().category, ErrorCategory::SecurityViolation);
        EXPECT_FALSE(std::filesystem::exists(outBadTarget));
    }

    // 6. Cancellation via stop_token
    {
        std::stop_source cancelSrc;
        cancelSrc.request_stop();
        Patch::ApplyOptions opts{};
        opts.oldPath       = oldDir;
        opts.patchFilePath = patchFile;
        opts.outputPath    = tmp.path / "out_cancel";
        auto r = Patch::PatchApplier::apply(opts, {}, cancelSrc.get_token());
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::Cancelled);
        EXPECT_EQ(r.error().category, ErrorCategory::Cancelled);
    }

    // 7. Deterministic fuzz mutations of patch bytes -> NEVER crash, always return clean Error!
    {
        std::ifstream ifs(patchFile, std::ios::binary | std::ios::ate);
        const auto sz = static_cast<std::size_t>(ifs.tellg());
        ifs.seekg(0);
        std::vector<std::uint8_t> raw(sz);
        ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz));

        for (int trial = 0; trial < 12; ++trial)
        {
            auto mutated = raw;
            if (trial == 0)
            {
                mutated.resize(std::min<std::size_t>(16, mutated.size())); // truncated
            }
            else
            {
                const std::size_t pos = (static_cast<std::size_t>(trial) * 97u) % mutated.size();
                mutated[pos] ^= 0xFFu;
            }
            const auto badFile = tmp.path / ("fuzz_" + std::to_string(trial) + ".hdiff");
            const auto outDir  = tmp.path / ("fuzz_out_" + std::to_string(trial));
            writeBytes(badFile, mutated);

            Patch::ApplyOptions opts{};
            opts.oldPath                = oldDir;
            opts.patchFilePath          = badFile;
            opts.outputPath             = outDir;
            opts.expectedTargetTreeHash = genRes->targetTreeHash;
            auto r = Patch::PatchApplier::apply(opts);
            EXPECT_FALSE(r.has_value()) << "Mutated trial " << trial << " unexpectedly succeeded";
            EXPECT_FALSE(std::filesystem::exists(outDir));
        }
    }

    // 8. BaseTreeHashMismatch when oldDir is tampered
    {
        writeText(oldDir / "App.exe", "tampered");
        Patch::ApplyOptions opts{};
        opts.oldPath              = oldDir;
        opts.patchFilePath        = patchFile;
        opts.outputPath           = tmp.path / "out_base";
        opts.expectedBaseTreeHash = genRes->baseTreeHash;
        auto r = Patch::PatchApplier::apply(opts);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code, ErrorCode::BaseTreeHashMismatch);
        EXPECT_EQ(r.error().category, ErrorCategory::InputMismatch);
    }
}

TEST(DirectoryDeltaTest, BoundedOpenFileHandlesAcrossManyFiles)
{
    ScopedTempDir tmp;
    const auto    oldDir    = tmp.path / "many_old";
    const auto    newDir    = tmp.path / "many_new";
    const auto    outDir    = tmp.path / "many_out";
    const auto    patchFile = tmp.path / "many.hdiff";

    for (int i = 0; i < 180; ++i)
    {
        const std::string rel = "dir_" + std::to_string(i / 20) + "/file_" + std::to_string(i) + ".dat";
        writeText(oldDir / rel, "old-content-" + std::to_string(i) + "-" + std::string(200, 'A'));
        writeText(newDir / rel, (i % 3 == 0)
                                    ? ("new-content-" + std::to_string(i) + "-" + std::string(200, 'B'))
                                    : ("old-content-" + std::to_string(i) + "-" + std::string(200, 'A')));
    }

    Diff::CreateOptions cOpts{};
    cOpts.format              = PatchFormat::HDiffDirZstd;
    cOpts.oldPath             = oldDir;
    cOpts.newPath             = newDir;
    cOpts.outputPatchFilePath = patchFile;
    auto genRes = Diff::PatchGenerator::create(cOpts);
    ASSERT_TRUE(genRes.has_value());

    Patch::ApplyOptions aOpts{};
    aOpts.oldPath                    = oldDir;
    aOpts.patchFilePath              = patchFile;
    aOpts.outputPath                 = outDir;
    aOpts.expectedBaseTreeHash       = genRes->baseTreeHash;
    aOpts.expectedTargetTreeHash     = genRes->targetTreeHash;
    aOpts.limits.maxOpenFileHandles  = 12; // Strict FD cap far below 180 files!
    auto appRes = Patch::PatchApplier::apply(aOpts);
    ASSERT_TRUE(appRes.has_value()) << appRes.error().message;
    EXPECT_EQ(appRes->filesWritten, 180u);
    EXPECT_EQ(*appRes->computedTargetTreeHash, genRes->targetTreeHash);
}
#endif

#if defined(HES_DELTA_CLI_EXE_PATH)
TEST(HesDeltaCliTest, SubcommandsAndStructuredExitCodes)
{
    ScopedTempDir tmp;
    const auto    oldDir    = tmp.path / "cli_old";
    const auto    newDir    = tmp.path / "cli_new";
    const auto    outDir    = tmp.path / "cli_out";
    const auto    patchFile = tmp.path / "cli.hdiff";

    writeBytes(oldDir / "App.exe", makeRealisticBinary(64u * 1024u, 9));
    writeBytes(newDir / "App.exe", makeRealisticBinary(64u * 1024u, 10));

    auto runCli = [&](const std::string& args) -> int {
#ifdef _WIN32
        std::wstring wExe  = std::filesystem::path(HES_DELTA_CLI_EXE_PATH).wstring();
        std::wstring wArgs = std::filesystem::path(std::u8string_view(
            reinterpret_cast<const char8_t*>(args.data()), args.size())).wstring();
        std::wstring cmd = L"\"" + wExe + L"\" " + wArgs;
        STARTUPINFOW        si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            return 9999;
        WaitForSingleObject(pi.hProcess, 20000);
        DWORD ec = 9998;
        GetExitCodeProcess(pi.hProcess, &ec);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return static_cast<int>(ec);
#else
        const std::string cmd = "\"" + std::string(HES_DELTA_CLI_EXE_PATH) + "\" " + args + " >/dev/null 2>&1";
        const int rc = std::system(cmd.c_str());
        if (rc == -1) return 9999;
        return WIFEXITED(rc) ? WEXITSTATUS(rc) : 9998;
#endif
    };

    auto u8 = [](const std::filesystem::path& p) {
        const auto s = p.u8string();
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    };

    EXPECT_EQ(runCli("tree-hash --dir \"" + u8(oldDir) + "\" --json"), 0);
    EXPECT_EQ(runCli("diff --old \"" + u8(oldDir) + "\" --new \"" + u8(newDir) + "\" --out \"" + u8(patchFile) + "\" --format hdiff-dir-zstd --json"), 0);
    EXPECT_EQ(runCli("inspect --patch \"" + u8(patchFile) + "\" --json"), 0);
    EXPECT_EQ(runCli("patch --old \"" + u8(oldDir) + "\" --patch \"" + u8(patchFile) + "\" --out \"" + u8(outDir) + "\" --json"), 0);

    // Exit code 2: Usage error
    EXPECT_EQ(runCli("unknown-cmd"), 2);
    // Exit code 3: InputMismatch (wrong base hash)
    EXPECT_EQ(runCli("patch --old \"" + u8(oldDir) + "\" --patch \"" + u8(patchFile) + "\" --out \"" + u8(tmp.path / "bad_base") + "\" --expected-base-hash " + std::string(64, '0')), 3);
    // Exit code 4: SecurityViolation (max-output-bytes bomb limit)
    EXPECT_EQ(runCli("inspect --patch \"" + u8(patchFile) + "\" --max-output-bytes 16"), 4);
}
#endif
