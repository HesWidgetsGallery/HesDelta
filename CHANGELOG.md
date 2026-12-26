# Changelog

All notable changes to **HesDelta** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Fixed

- **`PatchInspector::validateLimits` Expansion-Ratio Guard (`a996f73`)**: Computed `maxExpansionRatio` against net output growth `(expectedNewTotalBytes - expectedOldTotalBytes) / patchFileSizeBytes` instead of total output size `expectedNewTotalBytes / patchFileSizeBytes`. Bytes copied verbatim from the existing base tree do not expand out of the patch payload, eliminating false-positive `ResourceLimitExceeded` / `ArchiveBombDetected` rejections on legitimate `>= 1 MiB` binary deltas for large (~500 MiB) applications while preserving true zip/patch-bomb protection.

## [1.0.0] - 2026-12-25

First stable production release of **HesDelta**, freezing the **same-toolchain C++23 ABI (`SOVERSION = 1`)** after passing all quality gates and full 3-OS GitHub Actions CI verification (**Windows MSVC**, **Linux GCC 14**, **macOS 15 AppleClang**).

### Changed

- **ABI Freeze (`SOVERSION = 1`)**: Bumped project version to `1.0.0` (`ABI=1` baked into `HES_DELTA_FEATURE_SET_HASH`) with frozen public C++23 headers, `PatchFormat` enum IDs, `TreeHash-v1` byte specification, and `hes-delta` CLI exit codes.
- **macOS CI Efficiency**: Consolidated `macos-15` full-shared and client-patch-only checks into a single job to avoid arm64 runner queue contention while maintaining 100% coverage.

### Fixed

- **ELF / Mach-O Third-Party Symbol Isolation**: Defined `ZSTDERRORLIB_VISIBLE=`, `ZDICTLIB_VISIBLE=`, and `FSE_PUBLIC_API=` alongside `-Wl,--exclude-libs,ALL` on Linux, eliminating the `ZSTD_getErrorString` export leak on ELF/Mach-O (`0` leaked third-party symbols verified on Windows PE, Linux ELF, and macOS Mach-O).
- **macOS AppleClang `std::stop_token` Support**: Automatically propagated `-fexperimental-library` for `AppleClang` C++ builds (internal `OBJECT` targets and `PUBLIC` `Hes::Delta` interface) so `<stop_token>` builds seamlessly on macOS 15.
- **CMake `find_package(HesDelta)` Target Name**: Set `EXPORT_NAME Delta` on `HesDelta` so `install(EXPORT HesDeltaTargets NAMESPACE Hes::)` exports the exact canonical target `Hes::Delta` (verified end-to-end by an installed downstream `find_package(HesDelta CONFIG REQUIRED COMPONENTS Patch Diff DirDiff Zstd Lzma2)` consumer build in CI).

## [0.3.0] - 2026-12-25

### Added

- **Optional Hidden-Visibility LZMA2 Compression Plugin (`HES_DELTA_WITH_LZMA2`)**:
  - Vendored trimmed official **LZMA SDK** (`third_party/lzma/C/`, Public Domain) compiled as hidden-visibility `hes_delta_lzma_obj` with **0 exported third-party symbols**.
  - Read/write trimmed just like Zstd: patch-only builds omit `Lzma2Enc`/`LzmaEnc`/`LzFind`/`MtCoder`/`Threads` and only compile `CpuArch.c`, `LzmaDec.c`, and `Lzma2Dec.c`.
  - Implemented per-session `Lzma2DecompressPlugin` and `Lzma2CompressPlugin` (`src/Internal/Compression/Lzma2Plugin.h/.cpp`) with strict pre-allocation **LZMA2 dictionary-size bomb guard** (rejects malicious `propByte` values requesting dictionaries exceeding `maxCacheMemoryBytes`, e.g., 4 GiB `propByte=40`, before allocating dictionary memory).
  - Enabled full directory & single-file support for `hdiff-dir-lzma2` and `hdiff-file-lzma2` across `PatchInspector`, `PatchApplier`, `PatchGenerator`, `hes-delta` CLI, and `Format::usesLzma2()`.
- **Public Header Hygiene, Fuzz, Stress & Sanitizer Verification**:
  - Added `PublicHeaderPurityTest.cpp` compile-time gate asserting `<Hes/Delta/Delta.h>` leaks zero Windows, HDiffPatch, Zstd, LZMA, Qt, or Boost macros.
  - Added `HesDeltaStressAndLzma2Test.cpp` covering LZMA2 directory & single-file round-trips, 4 GiB LZMA2 dictionary bomb rejection, a 240-case deterministic corpus mutation fuzz campaign across directory & single-file formats, 12 MiB multi-file patching under a strict 4 MiB cache cap + concurrent mid-stream cancellation, and >270-char deep nested paths (**14/14 CTest passing**).
  - Verified **strict whitelist DLL export hygiene** (`dumpbin /EXPORTS`): 100% of exported symbols belong exclusively to `Hes::Delta` + `hes_delta_abi_features_0x*` (38 exports full, 35 exports slim patch-only, 0 unauthorized symbols).
  - Added `dev-msvc-asan` preset, propagated ASan instrumentation cleanly across all embedded object libraries and GoogleTest, and added automatic compiler-matched `clang_rt.asan_dynamic-x86_64.dll` staging (**14/14 passing under live MSVC ASan**).
- **Cross-Platform POSIX I/O Hardening & GitHub Actions CI (`.github/workflows/ci.yml`)**:
  - Upgraded POSIX `ReadOnlyFileStream` and `GuardedOutputFileStream` to 64-bit positioned `open(O_NOFOLLOW|O_CLOEXEC)` / `fstat` / `pread` / `pwrite` / `fsync` (eliminating seek-cursor races and 32-bit `long` limits on Linux/macOS) and enabled `\\?\` long-path support in `isSymlinkOrReparsePoint` on Windows.
  - Added multi-platform GitHub Actions CI matrix across **Windows MSVC** (full shared, slim patch-only, static, ASan), **Linux Ubuntu 24.04** (GCC 14 full shared + `cmake --install` + downstream `find_package` consumer test, GCC 14 slim patch-only, Clang 18 ASan+UBSan), and **macOS 15 AppleClang** (full shared + slim patch-only), including per-OS exported symbol hygiene checks.

## [0.2.0] - 2026-12-25

### Added

- **Architecture & Documentation Baseline**
  - Complete standalone design specification in `HesDeltaDesign.md` and `Docs/01`–`07` covering architecture boundaries, patch formats, `TreeHash-v1`, HDiffPatch integration & I/O safety, threat model, C++23 public API, `hes-delta` CLI, and CMake/testing quality gates.
- **Single-Library Layered CMake Architecture (`Hes::Delta`)**
  - Pure C++23 foundation library with zero Qt and zero Boost dependencies, linking only `Hes::Security` (`Hash` component).
  - Strictly layered internal hidden-visibility `OBJECT` targets (`hes_delta_core_obj`, `hes_delta_safety_obj`, `hes_delta_zstd_obj`, `hes_delta_hpatch_obj`, `hes_delta_hdiff_obj`, `hes_delta_internal_obj`, `hes_delta_patch_obj`, `hes_delta_diff_obj`).
  - Read/write compile-time feature trimming (`HES_DELTA_WITH_PATCH`, `HES_DELTA_WITH_DIFF`, `HES_DELTA_WITH_DIR_DIFF`, `HES_DELTA_WITH_ZSTD`, `HES_DELTA_BUILD_CLI`) protected by a link-time **Feature-Set Hash** ABI gate (`hes_delta_abi_features_0x...`).
  - Two verified presets in `CMakePresets.json`: `dev-msvc` (full engine + CLI + tests) and `client-patch-only-msvc` (slim patch-only client, ~59% smaller DLL footprint).
- **Vendored Zero-Leak Third-Party Engines**
  - Trimmed upstream **HDiffPatch v5.1.3** (MIT) and **Zstandard** (BSD-3-Clause) statically embedded with hidden visibility (`ZSTDLIB_VISIBLE=`, `ZSTD_DLL_EXPORT=0`), guaranteeing 0 exported third-party symbols and zero ODR conflicts when co-linked with `Hes::Network`.
- **Core, Safety & `TreeHash-v1` Engine**
  - Structured exception-free `Result<T>` (`std::expected<T, Error>`) with `ErrorCategory` and `ErrorCode`, `ResourceLimits`, throttled `ProgressCallback`, and cooperative `std::stop_token` cancellation.
  - `Safety::PathSanitizer` & `Safety::CaseConflictTracker` rejecting path traversal, absolute/UNC/drive paths, NUL/control bytes, Windows reserved device names, NTFS ADS (`:`), trailing dots/spaces, symlinks/reparse points, and case-insensitive collisions.
  - `Safety::TreeHasher` implementing `TreeHash-v1` (SHA-256 default, optional BLAKE3, prefix exclusion, bit-identical with `HesUpdater::Engine::TreeHasher`).
- **Format Inspection, Patch Application & Diff Generation**
  - `Format::PatchInspector`: zero-extraction header preflight for directory and single-file patches (`hdiff-dir-zstd`, `hdiff-dir-raw`, `hdiff-file-zstd`, `hdiff-file-raw`) with patch-bomb budget enforcement.
  - `Patch::PatchApplier`: strict read-only base input + clean empty output directory invariant, 100% pre-write path validation, bounded open file handles, bounded cache memory budget (default 64 MiB), anti-TOCTOU patch SHA-256 verification, pre/post `TreeHash-v1` verification, and automatic incomplete output cleanup on failure/cancellation.
  - `Diff::PatchGenerator`: directory and single-file binary diff generation (in-memory and streaming `useStreamDiff` modes) with configurable Zstd level and thread count.
- **Standalone Offline CLI (`hes-delta`) & GoogleTest Verification Suite**
  - `hes-delta` CLI supporting `diff`, `patch`, `inspect`, `tree-hash`, machine-readable `--json`, and structured exit codes (`0`, `2`, `3`, `4`, `5`, `130`).
  - Comprehensive GoogleTest suite (`tests/HesDeltaTest.cpp`) covering ABI gate, path sanitizer, fixed `TreeHash-v1` vectors, directory/single-file Zstd & Raw round-trips, bounded file handles across many files, resource limits, corruption fuzzing, cancellation, and CLI integration.
