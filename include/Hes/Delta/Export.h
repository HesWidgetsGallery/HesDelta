#pragma once

#if defined(HES_DELTA_STATIC_DEFINE)
    #define HES_DELTA_API
#elif defined(_WIN32) || defined(__CYGWIN__)
    #if defined(HES_DELTA_EXPORTS)
        #define HES_DELTA_API __declspec(dllexport)
    #else
        #define HES_DELTA_API __declspec(dllimport)
    #endif
#elif defined(__GNUC__) || defined(__clang__)
    #define HES_DELTA_API __attribute__((visibility("default")))
#else
    #define HES_DELTA_API
#endif

#if defined(_MSC_VER)
    #define HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_PUSH \
        __pragma(warning(push))                          \
        __pragma(warning(disable : 4251))
    #define HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_POP \
        __pragma(warning(pop))
#else
    #define HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_PUSH
    #define HES_DELTA_DISABLE_DLL_INTERFACE_WARNING_POP
#endif
