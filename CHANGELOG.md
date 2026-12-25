# Changelog

All notable changes to **HesDelta** will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
