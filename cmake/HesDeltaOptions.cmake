# HesDelta component & build options, dependency validation, and Feature-Set Hash

set(_hes_delta_is_top_level OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_hes_delta_is_top_level ON)
endif()

option(BUILD_SHARED_LIBS "Build HesDelta as a shared library" ON)

# --- Logical component trimming switches (Docs/07 §2) ---
option(HES_DELTA_WITH_PATCH    "Enable PatchInspector and PatchApplier (client decode runtime)" ON)
option(HES_DELTA_WITH_DIFF     "Enable PatchGenerator (CI/release encode runtime)"              OFF)
option(HES_DELTA_WITH_DIR_DIFF "Enable directory-level diff/patch (dir_diff / dir_patch)"       ON)
option(HES_DELTA_WITH_ZSTD     "Enable embedded hidden-visibility Zstandard compression plugin" ON)
option(HES_DELTA_WITH_LZMA2    "Enable optional LZMA2 compression plugin (v0.3 reserved)"       OFF)

# --- Auxiliary options ---
option(HES_DELTA_BUILD_CLI         "Build standalone hes-delta offline CLI"                     OFF)
option(HES_DELTA_BUILD_TESTS       "Build HesDelta GoogleTest suite and hygiene gates"          ${_hes_delta_is_top_level})
option(HES_DELTA_ENABLE_SANITIZERS "Enable ASan/UBSan where supported"                          OFF)
option(HES_DELTA_INSTALL           "Generate CMake install and package config rules"            ${_hes_delta_is_top_level})

# --- Configure-time dependency validation (Docs/07 §2) ---
if(HES_DELTA_WITH_LZMA2)
    message(FATAL_ERROR "HesDelta: HES_DELTA_WITH_LZMA2 is reserved for v0.3.0; keep OFF in v0.2.x.")
endif()

if(HES_DELTA_WITH_DIR_DIFF AND NOT (HES_DELTA_WITH_PATCH OR HES_DELTA_WITH_DIFF))
    message(FATAL_ERROR "HesDelta: HES_DELTA_WITH_DIR_DIFF=ON requires HES_DELTA_WITH_PATCH=ON or HES_DELTA_WITH_DIFF=ON.")
endif()

if(HES_DELTA_BUILD_CLI)
    if(NOT HES_DELTA_WITH_PATCH OR NOT HES_DELTA_WITH_DIFF)
        message(FATAL_ERROR
            "HesDelta: HES_DELTA_BUILD_CLI=ON requires both HES_DELTA_WITH_PATCH=ON and HES_DELTA_WITH_DIFF=ON.")
    endif()
endif()

# Normalize canonical 0/1 feature flags for Config.h.in & deterministic hash
function(_hes_delta_norm_bool _in_var _out_var)
    if(${_in_var})
        set(${_out_var} 1 PARENT_SCOPE)
    else()
        set(${_out_var} 0 PARENT_SCOPE)
    endif()
endfunction()

_hes_delta_norm_bool(HES_DELTA_WITH_PATCH    HES_DELTA_HAS_PATCH)
_hes_delta_norm_bool(HES_DELTA_WITH_DIFF     HES_DELTA_HAS_DIFF)
_hes_delta_norm_bool(HES_DELTA_WITH_DIR_DIFF HES_DELTA_HAS_DIR_DIFF)
_hes_delta_norm_bool(HES_DELTA_WITH_ZSTD     HES_DELTA_HAS_ZSTD)
_hes_delta_norm_bool(HES_DELTA_WITH_LZMA2    HES_DELTA_HAS_LZMA2)

# Deterministic 64-bit Feature-Set Hash (Docs/05 §3 & Docs/07 §2)
set(_hes_delta_feature_spec
    "ABI=${PROJECT_VERSION_MAJOR};"
    "DIFF=${HES_DELTA_HAS_DIFF};"
    "DIR_DIFF=${HES_DELTA_HAS_DIR_DIFF};"
    "LZMA2=${HES_DELTA_HAS_LZMA2};"
    "PATCH=${HES_DELTA_HAS_PATCH};"
    "ZSTD=${HES_DELTA_HAS_ZSTD};"
)
string(JOIN "" _hes_delta_feature_string ${_hes_delta_feature_spec})
string(SHA256 _hes_delta_feature_sha256 "${_hes_delta_feature_string}")
string(SUBSTRING "${_hes_delta_feature_sha256}" 0 16 HES_DELTA_FEATURE_SET_HASH)
