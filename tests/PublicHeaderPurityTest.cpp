// Public Header Hygiene Gate (Docs/03 §1.2, Docs/05 §1, Docs/07 §5)
// Including ONLY <Hes/Delta/Delta.h> MUST NEVER leak Windows headers, HDiffPatch types/macros,
// Zstandard macros, or LZMA SDK macros into consumer translation units!

#include <Hes/Delta/Delta.h>

// 1. Zero Win32 leakage
#if defined(_WINDOWS_) || defined(WINAPI) || defined(CreateFileW) || defined(INVALID_HANDLE_VALUE)
    #error "HesDelta public header leaked <windows.h> macros!"
#endif

// 2. Zero HDiffPatch leakage
#if defined(HPatch_patch_h) || defined(HPatch_patch_types_h) || defined(HDiff_diff_h) || defined(hpatch_TRUE)
    #error "HesDelta public header leaked HDiffPatch headers or macros!"
#endif

// 3. Zero Zstandard leakage
#if defined(ZSTD_H_235446) || defined(ZSTD_VERSION_NUMBER) || defined(ZSTDLIB_API)
    #error "HesDelta public header leaked Zstandard headers or macros!"
#endif

// 4. Zero LZMA SDK leakage
#if defined(__LZMA2_DEC_H) || defined(__LZMA_DEC_H) || defined(LZMA_PROPS_SIZE) || defined(SZ_OK)
    #error "HesDelta public header leaked LZMA SDK headers or macros!"
#endif

// 5. Zero Qt / Boost leakage
#if defined(QT_VERSION) || defined(Q_OBJECT) || defined(BOOST_VERSION)
    #error "HesDelta public header leaked Qt or Boost macros!"
#endif

#include <gtest/gtest.h>

TEST(PublicHeaderHygieneTest, ZeroThirdPartyAndPlatformMacroLeakage)
{
    Hes::Delta::Detail::requireMatchingFeatureSetSymbol();
    EXPECT_EQ(Hes::Delta::versionMajor(), 0u);
    EXPECT_EQ(Hes::Delta::versionMinor(), 3u);
    EXPECT_EQ(Hes::Delta::versionString(), "0.3.0");
    EXPECT_TRUE(Hes::Delta::Format::usesZstd(Hes::Delta::Format::PatchFormat::HDiffDirZstd));
    EXPECT_TRUE(Hes::Delta::Format::usesLzma2(Hes::Delta::Format::PatchFormat::HDiffDirLzma2));
    EXPECT_FALSE(Hes::Delta::Format::usesLzma2(Hes::Delta::Format::PatchFormat::HDiffDirZstd));
}
