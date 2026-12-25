cmake_minimum_required(VERSION 3.21)

project(HesDelta
    VERSION 1.0.0
    DESCRIPTION "HesOrg Cross-Platform C++23 Binary & Directory Delta Engine (Zero Qt, HDiffPatch + Zstd + optional LZMA2)"
    LANGUAGES C CXX
)

# Pure C++23 zero-Qt library: never inherit Qt AUTOMOC/AUTOUIC/AUTORCC from parent superprojects.
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR
   AND NOT CMAKE_CONFIGURATION_TYPES
   AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "HesDelta build configuration" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(HesDeltaOptions)
include(HesDeltaDependencies)

# ---------------------------------------------------------------------------
# Generate Feature Configuration Header (Config.h + Feature-Set Hash)
# ---------------------------------------------------------------------------
set(_hes_delta_generated_include_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${_hes_delta_generated_include_dir}/Hes/Delta")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Config.h.in"
    "${_hes_delta_generated_include_dir}/Hes/Delta/Config.h"
    @ONLY
)

# ---------------------------------------------------------------------------
# Helper: Layer-Scoped Internal OBJECT Target (Strict Hidden Visibility)
# ---------------------------------------------------------------------------
function(hes_delta_add_layer_object target_name)
    cmake_parse_arguments(ARG "" "" "SOURCES;PRIVATE_DIRS;PRIVATE_DEFS;LINK_DEPS" ${ARGN})

    add_library(${target_name} OBJECT ${ARG_SOURCES})
    target_compile_features(${target_name} PRIVATE cxx_std_23)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_include_directories(${target_name}
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${_hes_delta_generated_include_dir}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    if(ARG_PRIVATE_DIRS)
        target_include_directories(${target_name} SYSTEM PRIVATE ${ARG_PRIVATE_DIRS})
    endif()
    target_compile_definitions(${target_name} PRIVATE ${ARG_PRIVATE_DEFS})
    if(BUILD_SHARED_LIBS)
        target_compile_definitions(${target_name} PRIVATE HES_DELTA_EXPORTS)
    else()
        target_compile_definitions(${target_name} PRIVATE HES_DELTA_STATIC_DEFINE)
    endif()
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
        target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        if(APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>)
        endif()
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        endif()
    endif()
    if(ARG_LINK_DEPS)
        target_link_libraries(${target_name} PRIVATE ${ARG_LINK_DEPS})
    endif()
endfunction()

set(_hes_delta_all_objects "")

# ---------------------------------------------------------------------------
# Layer 1: Core (Always Enabled, Zero Third-Party Deps)
# ---------------------------------------------------------------------------
hes_delta_add_layer_object(hes_delta_core_obj
    SOURCES
        src/Core/Error.cpp
        src/Core/Version.cpp
        src/Format/PatchFormat.cpp
)
list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_core_obj>)

# ---------------------------------------------------------------------------
# Layer 2: Safety & TreeHash-v1 (Always Enabled, Links Hes::Security Hash)
# ---------------------------------------------------------------------------
hes_delta_add_layer_object(hes_delta_safety_obj
    SOURCES
        src/Safety/PathSanitizer.cpp
        src/Safety/TreeHasher.cpp
    LINK_DEPS
        Hes::Security
)
list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_safety_obj>)

# ---------------------------------------------------------------------------
# Third-Party Hidden Static Objects: Zstandard (0 exported symbols)
# ---------------------------------------------------------------------------
if(HES_DELTA_WITH_ZSTD)
    add_library(hes_delta_zstd_obj OBJECT ${HES_DELTA_ZSTD_SOURCES})
    set_target_properties(hes_delta_zstd_obj PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    target_compile_definitions(hes_delta_zstd_obj PRIVATE
        ZSTDLIB_VISIBLE=
        ZSTDLIB_VISIBILITY=
        ZSTDERRORLIB_VISIBLE=
        ZSTDERRORLIB_VISIBILITY=
        ZDICTLIB_VISIBLE=
        ZDICTLIB_VISIBILITY=
        FSE_PUBLIC_API=
        ZSTD_DLL_EXPORT=0
        ZSTD_DISABLE_ASM=1
        ZSTD_LEGACY_SUPPORT=0
        $<$<BOOL:${MSVC}>:_CRT_SECURE_NO_WARNINGS>
    )
    target_include_directories(hes_delta_zstd_obj PRIVATE
        "${HES_DELTA_ZSTD_INCLUDE_DIR}"
        "${HES_DELTA_ZSTD_INCLUDE_DIR}/common"
    )
    if(MSVC)
        target_compile_options(hes_delta_zstd_obj PRIVATE /W0 /utf-8)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_zstd_obj PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(hes_delta_zstd_obj PRIVATE -w)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_zstd_obj PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        endif()
    endif()
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_zstd_obj>)
endif()

# ---------------------------------------------------------------------------
# Third-Party Hidden Static Objects: LZMA2 (optional v0.3.0, 0 exported symbols)
# ---------------------------------------------------------------------------
if(HES_DELTA_WITH_LZMA2)
    add_library(hes_delta_lzma_obj OBJECT ${HES_DELTA_LZMA_SOURCES})
    set_target_properties(hes_delta_lzma_obj PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    target_compile_definitions(hes_delta_lzma_obj PRIVATE
        _7ZIP_ST=0
        $<$<BOOL:${MSVC}>:_CRT_SECURE_NO_WARNINGS>
        $<$<NOT:$<BOOL:${HES_DELTA_WITH_DIFF}>>:Z7_ST>
    )
    target_include_directories(hes_delta_lzma_obj PRIVATE
        "${HES_DELTA_LZMA_INCLUDE_DIR}"
    )
    if(MSVC)
        target_compile_options(hes_delta_lzma_obj PRIVATE /W0 /utf-8)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_lzma_obj PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(hes_delta_lzma_obj PRIVATE -w)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_lzma_obj PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        endif()
    endif()
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_lzma_obj>)
endif()

# ---------------------------------------------------------------------------
# Third-Party Hidden Static Objects: HDiffPatch (Split Patch vs Diff!)
# ---------------------------------------------------------------------------
set(_hdp_common_defs
    _IS_NEED_DIR_DIFF_PATCH=${HES_DELTA_HAS_DIR_DIFF}
    _IS_NEED_SINGLE_STREAM_DIFF=1
    _IS_NEED_WINDOW_DIFF=1
    _IS_USED_MULTITHREAD=1
    _IS_OUT_DIFF_INFO=0
    $<$<BOOL:${MSVC}>:_CRT_SECURE_NO_WARNINGS>
    $<$<BOOL:${MSVC}>:_IS_USED_WIN32_UTF8_WAPI=1>
)

if(HES_DELTA_WITH_PATCH OR HES_DELTA_WITH_DIFF)
    add_library(hes_delta_hpatch_obj OBJECT ${HES_DELTA_HPATCH_SOURCES})
    set_target_properties(hes_delta_hpatch_obj PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    target_include_directories(hes_delta_hpatch_obj PRIVATE
        "${HES_DELTA_HDIFFPATCH_DIR}"
        "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch"
        "${HES_DELTA_HDIFFPATCH_DIR}/libParallel"
    )
    target_compile_definitions(hes_delta_hpatch_obj PRIVATE ${_hdp_common_defs})
    if(MSVC)
        target_compile_options(hes_delta_hpatch_obj PRIVATE /W0 /utf-8)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_hpatch_obj PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(hes_delta_hpatch_obj PRIVATE -w)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_hpatch_obj PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        endif()
    endif()
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_hpatch_obj>)
endif()

if(HES_DELTA_WITH_DIFF)
    add_library(hes_delta_hdiff_obj OBJECT
        ${HES_DELTA_HDIFF_C_SOURCES}
        ${HES_DELTA_HDIFF_CXX_SOURCES}
    )
    set_target_properties(hes_delta_hdiff_obj PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    target_include_directories(hes_delta_hdiff_obj PRIVATE
        "${HES_DELTA_HDIFFPATCH_DIR}"
        "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HPatch"
        "${HES_DELTA_HDIFFPATCH_DIR}/libHDiffPatch/HDiff"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_patch"
        "${HES_DELTA_HDIFFPATCH_DIR}/dirDiffPatch/dir_diff"
        "${HES_DELTA_HDIFFPATCH_DIR}/libParallel"
    )
    target_compile_definitions(hes_delta_hdiff_obj PRIVATE ${_hdp_common_defs})
    if(MSVC)
        target_compile_options(hes_delta_hdiff_obj PRIVATE /W0 /utf-8)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_hdiff_obj PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(hes_delta_hdiff_obj PRIVATE -w)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes_delta_hdiff_obj PRIVATE -fsanitize=address -fno-omit-frame-pointer)
        endif()
    endif()
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_hdiff_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 3: Internal Compression Plugins + Safe Streams (Zstd / LZMA2 / Raw)
# ---------------------------------------------------------------------------
if(HES_DELTA_WITH_PATCH OR HES_DELTA_WITH_DIFF)
    hes_delta_add_layer_object(hes_delta_internal_obj
        SOURCES
            src/Internal/Compression/ZstdPlugin.cpp
            src/Internal/Compression/Lzma2Plugin.cpp
            src/Internal/Stream/SafeFileStream.cpp
        PRIVATE_DIRS
            "${HES_DELTA_HDIFFPATCH_DIR}"
            "${HES_DELTA_ZSTD_INCLUDE_DIR}"
            "${HES_DELTA_LZMA_INCLUDE_DIR}"
        PRIVATE_DEFS
            ${_hdp_common_defs}
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZSTDLIB_VISIBLE=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZSTDLIB_VISIBILITY=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZSTDERRORLIB_VISIBLE=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZSTDERRORLIB_VISIBILITY=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZDICTLIB_VISIBLE=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZDICTLIB_VISIBILITY=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:FSE_PUBLIC_API=>
            $<$<BOOL:${HES_DELTA_WITH_ZSTD}>:ZSTD_DLL_EXPORT=0>
        LINK_DEPS
            Hes::Security
    )
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_internal_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 4: Patch Runtime (PatchInspector + PatchApplier)
# ---------------------------------------------------------------------------
if(HES_DELTA_WITH_PATCH)
    hes_delta_add_layer_object(hes_delta_patch_obj
        SOURCES
            src/Format/PatchInspector.cpp
            src/Patch/PatchApplier.cpp
        PRIVATE_DIRS
            "${HES_DELTA_HDIFFPATCH_DIR}"
            "${HES_DELTA_ZSTD_INCLUDE_DIR}"
        PRIVATE_DEFS
            ${_hdp_common_defs}
        LINK_DEPS
            Hes::Security
    )
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_patch_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 5: Diff Generator (PatchGenerator, strictly excluded when WITH_DIFF=OFF)
# ---------------------------------------------------------------------------
if(HES_DELTA_WITH_DIFF)
    hes_delta_add_layer_object(hes_delta_diff_obj
        SOURCES
            src/Diff/PatchGenerator.cpp
        PRIVATE_DIRS
            "${HES_DELTA_HDIFFPATCH_DIR}"
            "${HES_DELTA_ZSTD_INCLUDE_DIR}"
        PRIVATE_DEFS
            ${_hdp_common_defs}
        LINK_DEPS
            Hes::Security
    )
    list(APPEND _hes_delta_all_objects $<TARGET_OBJECTS:hes_delta_diff_obj>)
endif()

# ---------------------------------------------------------------------------
# Single Physical Library: HesDelta (Alias: Hes::Delta)
# ---------------------------------------------------------------------------
add_library(HesDelta ${_hes_delta_all_objects})
add_library(Hes::Delta ALIAS HesDelta)

target_compile_features(HesDelta PUBLIC cxx_std_23)
set_target_properties(HesDelta PROPERTIES
    EXPORT_NAME Delta
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON
    VS_GLOBAL_VcpkgEnabled false
    VS_GLOBAL_VcpkgApplocalDeps false
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(HesDelta PUBLIC HES_DELTA_STATIC_DEFINE)
endif()

target_include_directories(HesDelta
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${_hes_delta_generated_include_dir}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(HesDelta
    PUBLIC
        Hes::Security
)
if(APPLE)
    set_target_properties(HesDelta PROPERTIES
        MACOSX_RPATH ON
        INSTALL_RPATH "@loader_path"
    )
    target_compile_options(HesDelta PUBLIC
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:AppleClang>>:-fexperimental-library>
    )
    target_link_options(HesDelta PUBLIC
        $<$<CXX_COMPILER_ID:AppleClang>:-fexperimental-library>
    )
elseif(UNIX)
    set_target_properties(HesDelta PROPERTIES
        INSTALL_RPATH "\$ORIGIN"
    )
    if(BUILD_SHARED_LIBS)
        target_link_options(HesDelta PRIVATE -Wl,--exclude-libs,ALL)
    endif()
endif()
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(HesDelta PRIVATE Threads::Threads)
endif()
if(HES_DELTA_ENABLE_SANITIZERS AND NOT MSVC)
    target_link_options(HesDelta PUBLIC -fsanitize=address,undefined)
endif()

# ---------------------------------------------------------------------------
# Optional Standalone Offline CLI: hes-delta (Docs/06)
# ---------------------------------------------------------------------------
if(HES_DELTA_BUILD_CLI)
    add_executable(hes-delta
        tools/hes-delta/main.cpp
    )
    target_compile_features(hes-delta PRIVATE cxx_std_23)
    set_target_properties(hes-delta PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
    )
    if(MSVC)
        target_compile_options(hes-delta PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
        target_compile_definitions(hes-delta PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes-delta PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(hes-delta PRIVATE -Wall -Wextra -Wpedantic)
        if(HES_DELTA_ENABLE_SANITIZERS)
            target_compile_options(hes-delta PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(hes-delta PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
    target_link_libraries(hes-delta PRIVATE Hes::Delta Hes::Security)
    hes_delta_stage_runtime_dlls(hes-delta)
endif()

# ---------------------------------------------------------------------------
# Automated Tests & Quality Gates (GoogleTest)
# ---------------------------------------------------------------------------
if(HES_DELTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install & Package Export Rules (active when consuming installed HesSecurity)
# ---------------------------------------------------------------------------
if(HES_DELTA_INSTALL AND NOT HES_DELTA_SECURITY_IS_SUBPROJECT)
    install(TARGETS HesDelta
        EXPORT HesDeltaTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    if(HES_DELTA_BUILD_CLI)
        install(TARGETS hes-delta RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/Hes"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(FILES "${_hes_delta_generated_include_dir}/Hes/Delta/Config.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/Hes/Delta"
    )
    install(EXPORT HesDeltaTargets
        FILE HesDeltaTargets.cmake
        NAMESPACE Hes::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesDelta"
    )
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/HesDeltaConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/HesDeltaConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesDelta"
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/HesDeltaConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/HesDeltaConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/HesDeltaConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesDelta"
    )
endif()
