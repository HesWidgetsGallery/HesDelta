# Third-Party Notices

**HesDelta** embeds trimmed, statically linked, hidden-visibility copies of the following open-source libraries under `third_party/`. None of their symbols are exported in `HesDelta`'s public ABI.

---

## 1. HDiffPatch

- **Upstream**: https://github.com/sisong/HDiffPatch
- **Version**: v5.1.3
- **License**: MIT License
- **Location**: `third_party/HDiffPatch/`
- **Full License Text**: [third_party/HDiffPatch/LICENSE](third_party/HDiffPatch/LICENSE)

## 2. Zstandard (zstd)

- **Upstream**: https://github.com/facebook/zstd
- **License**: Dual-licensed under BSD-3-Clause and GPL-2.0 (HesDelta elects the **BSD-3-Clause** license)
- **Location**: `third_party/zstd/`
- **Full License Text**: [third_party/zstd/LICENSE](third_party/zstd/LICENSE)

## 3. LZMA SDK (Optional, `HES_DELTA_WITH_LZMA2=ON`)

- **Upstream**: https://github.com/sisong/lzma (7-Zip / Igor Pavlov LZMA SDK)
- **License**: Public Domain
- **Location**: `third_party/lzma/`
- **Full License Text**: [third_party/lzma/LICENSE](third_party/lzma/LICENSE)

## 4. Runtime / Build-Time Dependencies (External)

- **HesSecurity** (`Hes::Security` — `Hash` component, sibling HesOrg library)
- **GoogleTest** (BSD-3-Clause, test targets only when `HES_DELTA_BUILD_TESTS=ON`)
