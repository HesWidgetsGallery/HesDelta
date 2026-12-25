add_executable(hes_delta_tests
    HesDeltaTest.cpp
    HesDeltaStressAndLzma2Test.cpp
    PublicHeaderPurityTest.cpp
)

target_compile_features(hes_delta_tests PRIVATE cxx_std_23)
set_target_properties(hes_delta_tests PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    VS_GLOBAL_VcpkgEnabled false
    VS_GLOBAL_VcpkgApplocalDeps false
)

if(MSVC)
    target_compile_options(hes_delta_tests PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
    target_compile_definitions(hes_delta_tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    if(HES_DELTA_ENABLE_SANITIZERS)
        target_compile_options(hes_delta_tests PRIVATE /fsanitize=address)
    endif()
else()
    target_compile_options(hes_delta_tests PRIVATE -Wall -Wextra -Wpedantic)
    if(HES_DELTA_ENABLE_SANITIZERS)
        target_compile_options(hes_delta_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(hes_delta_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()

target_link_libraries(hes_delta_tests
    PRIVATE
        Hes::Delta
        Hes::Security
        GTest::gtest_main
)

if(TARGET hes-delta)
    add_dependencies(hes_delta_tests hes-delta)
    target_compile_definitions(hes_delta_tests PRIVATE
        HES_DELTA_CLI_EXE_PATH="$<TARGET_FILE:hes-delta>"
    )
endif()

hes_delta_stage_runtime_dlls(hes_delta_tests)

include(GoogleTest)
gtest_discover_tests(hes_delta_tests
    DISCOVERY_TIMEOUT 30
)
