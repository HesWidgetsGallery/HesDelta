#include <Hes/Delta/Version.h>

extern "C" HES_DELTA_API void HES_DELTA_FEATURE_SET_SYMBOL() noexcept
{
}

namespace Hes::Delta
{

std::uint32_t versionMajor() noexcept
{
    return HES_DELTA_VERSION_MAJOR;
}

std::uint32_t versionMinor() noexcept
{
    return HES_DELTA_VERSION_MINOR;
}

std::uint32_t versionPatch() noexcept
{
    return HES_DELTA_VERSION_PATCH;
}

std::string_view versionString() noexcept
{
    return HES_DELTA_VERSION_STRING;
}

std::uint64_t featureSetHash() noexcept
{
    return HES_DELTA_FEATURE_SET_HASH;
}

} // namespace Hes::Delta
