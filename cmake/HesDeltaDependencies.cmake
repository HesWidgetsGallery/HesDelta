# =============================================================================
# HesDelta Dependency Resolution (Zero configure-time downloads for core libs!)
#   1. Hes::Security (Hash component)
#   2. Vendored trimmed HDiffPatch (third_party/HDiffPatch, MIT)
#   3. Vendored trimmed Zstandard  (third_party/zstd, BSD-3-Clause)
#   4. GoogleTest (only when HES_DELTA_BUILD_TESTS=ON)
# =============================================================================

set(HES_DELTA_SECURITY_DIR ""
    CACHE PATH "Optional path to HesSecurity source directory when not installed via find_package")

# ---------------------------------------------------------------------------
# 1. Hes::Security (Hash component)
# ---------------------------------------------------------------------------
set(HES_DELTA_OPENSSL_CRYPTO_DLL "")
set(HES_DELTA_SECURITY_IS_SUBPROJECT OFF)

if(NOT TARGET Hes::Security)
    find_package(HesSecurity CONFIG QUIET COMPONENTS Hash)
endif()

if(NOT TARGET Hes::Security)
    set(_hes_delta_sibling_security "")
    if(NOT HES_DELTA_SECURITY_DIR STREQUAL "")
        set(_hes_delta_sibling_security "${HES_DELTA_SECURITY_DIR}")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../HesSecurity/CMakeLists.txt")
        get_filename_component(_hes_delta_sibling_security "${CMAKE_CURRENT_SOURCE_DIR}/../HesSecurity" ABSOLUTE)
    endif()

    if(NOT _hes_delta_sibling_security STREQUAL "" AND EXISTS "${_hes_delta_sibling_security}/CMakeLists.txt")
        message(STATUS "HesDelta: Integrating sibling HesSecurity from '${_hes_delta_sibling_security}'")
        set(HES_SECURITY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(HES_SECURITY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(HES_SECURITY_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${_hes_delta_sibling_security}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/hes_security" EXCLUDE_FROM_ALL)
        set(HES_DELTA_SECURITY_IS_SUBPROJECT ON)
        get_directory_property(_sec_crypto_dll DIRECTORY "${_hes_delta_sibling_security}" DEFINITION HES_SECURITY_OPENSSL_CRYPTO_DLL)
        if(_sec_crypto_dll)
            set(HES_DELTA_OPENSSL_CRYPTO_DLL "${_sec_crypto_dll}")
        endif()
    else()
        message(FATAL_ERROR
            "HesDelta requires Hes::Security (Hash component). "
            "Install HesSecurity to CMAKE_PREFIX_PATH or pass -DHES_DELTA_SECURITY_DIR=<path>.")
    endif()
endif()

# Also capture OpenSSL crypto DLL from sibling HesSecurity cache if present on Windows
if(WIN32 AND HES_DELTA_OPENSSL_CRYPTO_DLL STREQUAL "")
    file(GLOB _hes_delta_cached_crypto
        "${CMAKE_CURRENT_SOURCE_DIR}/../HesSecurity/.cache/deps/openssl-*/win-x64-msvc/install/bin/libcrypto-*.dll"
    )
    list(LENGTH _hes_delta_cached_crypto _crypto_len)
    if(_crypto_len GREATER 0)
        list(GET _hes_delta_cached_crypto 0 HES_DELTA_OPENSSL_CRYPTO_DLL)
    endif()
endif()

# ---------------------------------------------------------------------------
# 2. Vendored trimmed HDiffPatch (strictly PRIVATE, hidden visibility)
# ---------------------------------------------------------------------------
set(HES_DELTA_HDIFFPATCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/HDiffPatch")
if(NOT EXISTS "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/patch.c")
    message(FATAL_ERROR "HesDelta: vendored HDiffPatch sources missing at '${HES_DELTA_HDIFFPATCH_DIR}'")
endif()

set(HES_DELTA_HPATCH_SOURCES
    "${HES_DELTA_HDIFFPATCH_DIR}/file_for_patch.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/patch.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/_hcache_old_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/_hcache_window_old_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/_hinput_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/_houtput_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/_hpatch_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch/hpatch_mt/hpatch_mt.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libParallel/parallel_import_c.c"
)

if(HES_DELTA_WITH_DIR_DIFF)
    list(APPEND HES_DELTA_HPATCH_SOURCES
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/dir_patch.c"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/dir_patch_tools.c"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/new_dir_output.c"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/new_stream.c"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/ref_stream.c"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch/res_handle_limit.c"
    )
endif()

set(HES_DELTA_HDIFF_C_SOURCES
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/limit_mem_diff/adler_roll.c"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatchLite/hpatch_lite.c"
)
set(HES_DELTA_HDIFF_CXX_SOURCES
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/diff.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/bytes_rle.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/compress_detect.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/match_block.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/match_inplace.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/suffix_string.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/libdivsufsort/divsufsort.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/libdivsufsort/divsufsort64.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/limit_mem_diff/digest_matcher.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/limit_mem_diff/stream_serialize.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/window_diff/covers_range.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff/private_diff/window_diff/window_matcher.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/libParallel/parallel_channel.cpp"
    "${HES_DELTA_HDIFFPATCH_DIR}/compress_parallel.cpp"
)
if(HES_DELTA_WITH_DIR_DIFF)
    list(APPEND HES_DELTA_HDIFF_CXX_SOURCES
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_diff/dir_diff.cpp"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_diff/dir_diff_tools.cpp"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_diff/dir_manifest.cpp"
    )
endif()

# ---------------------------------------------------------------------------
# 3. Vendored trimmed Zstandard (strictly PRIVATE, hidden visibility, 0 exports)
#    Client Patch-only builds omit zstd/lib/compress/*.c for minimal footprint!
# ---------------------------------------------------------------------------
set(HES_DELTA_ZSTD_INCLUDE_DIR "")
set(HES_DELTA_ZSTD_SOURCES "")
if(HES_DELTA_WITH_ZSTD)
    set(_hes_delta_zstd_lib "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zstd/lib")
    if(NOT EXISTS "${_hes_delta_zstd_lib}/zstd.h")
        message(FATAL_ERROR "HesDelta: vendored zstd sources missing at '${_hes_delta_zstd_lib}'")
    endif()
    set(HES_DELTA_ZSTD_INCLUDE_DIR "${_hes_delta_zstd_lib}")
    file(GLOB _zstd_common     "${_hes_delta_zstd_lib}/common/*.c")
    file(GLOB _zstd_decompress "${_hes_delta_zstd_lib}/decompress/*.c")
    set(HES_DELTA_ZSTD_SOURCES ${_zstd_common} ${_zstd_decompress})
    if(HES_DELTA_WITH_DIFF)
        file(GLOB _zstd_compress "${_hes_delta_zstd_lib}/compress/*.c")
        list(APPEND HES_DELTA_ZSTD_SOURCES ${_zstd_compress})
    endif()
endif()

# ---------------------------------------------------------------------------
# 3b. Vendored trimmed LZMA SDK (optional v0.3.0, strictly PRIVATE, hidden)
#     Client Patch-only builds omit Lzma2Enc / LzmaEnc / LzFind / MtCoder!
# ---------------------------------------------------------------------------
set(HES_DELTA_LZMA_INCLUDE_DIR "")
set(HES_DELTA_LZMA_SOURCES "")
if(HES_DELTA_WITH_LZMA2)
    set(_hes_delta_lzma_c "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lzma/C")
    if(NOT EXISTS "${_hes_delta_lzma_c}/Lzma2Dec.c")
        message(FATAL_ERROR "HesDelta: vendored LZMA SDK sources missing at '${_hes_delta_lzma_c}'")
    endif()
    set(HES_DELTA_LZMA_INCLUDE_DIR "${_hes_delta_lzma_c}")
    set(HES_DELTA_LZMA_SOURCES
        "${_hes_delta_lzma_c}/CpuArch.c"
        "${_hes_delta_lzma_c}/LzmaDec.c"
        "${_hes_delta_lzma_c}/Lzma2Dec.c"
    )
    if(HES_DELTA_WITH_DIFF)
        list(APPEND HES_DELTA_LZMA_SOURCES
            "${_hes_delta_lzma_c}/7zStream.c"
            "${_hes_delta_lzma_c}/Alloc.c"
            "${_hes_delta_lzma_c}/LzFind.c"
            "${_hes_delta_lzma_c}/LzFindMt.c"
            "${_hes_delta_lzma_c}/LzFindOpt.c"
            "${_hes_delta_lzma_c}/LzmaEnc.c"
            "${_hes_delta_lzma_c}/Lzma2Enc.c"
            "${_hes_delta_lzma_c}/MtCoder.c"
            "${_hes_delta_lzma_c}/MtDec.c"
            "${_hes_delta_lzma_c}/Threads.c"
        )
    endif()
endif()

# ---------------------------------------------------------------------------
# 4. GoogleTest (only when HES_DELTA_BUILD_TESTS=ON)
# ---------------------------------------------------------------------------
if(HES_DELTA_BUILD_TESTS)
    find_package(GTest CONFIG QUIET)
    if(NOT TARGET GTest::gtest_main)
        set(_sibling_gtest "")
        foreach(_cand
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesNetwork/build/dev-msvc/_deps/hes_googletest-src"
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesSecurity/build/dev-msvc/_deps/hes_googletest-src"
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesUpdater/build/dev-msvc/_deps/hes_googletest-src"
        )
            if(EXISTS "${_cand}/CMakeLists.txt")
                set(_sibling_gtest "${_cand}")
                break()
            endif()
        endforeach()

        set(_saved_shared ${BUILD_SHARED_LIBS})
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

        if(NOT _sibling_gtest STREQUAL "")
            message(STATUS "HesDelta: Reusing local GoogleTest sources from '${_sibling_gtest}'")
            add_subdirectory("${_sibling_gtest}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/hes_googletest" EXCLUDE_FROM_ALL)
        else()
            include(FetchContent)
            FetchContent_Declare(
                hes_delta_googletest
                GIT_REPOSITORY https://github.com/google/googletest.git
                GIT_TAG        v1.17.0
                GIT_SHALLOW    TRUE
            )
            FetchContent_MakeAvailable(hes_delta_googletest)
        endif()

        set(BUILD_SHARED_LIBS ${_saved_shared} CACHE BOOL "" FORCE)
    endif()

    foreach(_gt IN ITEMS gtest gtest_main)
        if(TARGET ${_gt})
            set_target_properties(${_gt} PROPERTIES
                VS_GLOBAL_VcpkgEnabled false
                VS_GLOBAL_VcpkgApplocalDeps false
            )
            if(HES_DELTA_ENABLE_SANITIZERS)
                if(MSVC)
                    target_compile_options(${_gt} PRIVATE /fsanitize=address)
                else()
                    target_compile_options(${_gt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
                endif()
            endif()
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Helper: Stage Windows runtime DLLs next to executables
# ---------------------------------------------------------------------------
function(hes_delta_stage_runtime_dlls target_name)
    if(WIN32 AND BUILD_SHARED_LIBS)
        if(TARGET HesDelta)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:HesDelta>"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
        if(TARGET HesSecurity)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:HesSecurity>"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
        if(TARGET blake3)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:blake3>"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
        if(NOT HES_DELTA_OPENSSL_CRYPTO_DLL STREQUAL "" AND EXISTS "${HES_DELTA_OPENSSL_CRYPTO_DLL}")
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${HES_DELTA_OPENSSL_CRYPTO_DLL}"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
    endif()
    if(MSVC AND HES_DELTA_ENABLE_SANITIZERS)
        get_filename_component(_hes_msvc_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(_hes_asan_dll "${_hes_msvc_bin_dir}/clang_rt.asan_dynamic-x86_64.dll")
        if(EXISTS "${_hes_asan_dll}")
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_hes_asan_dll}"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
    endif()
endfunction()
