#pragma once

#include <Hes/Delta/Global.h>

#include <cstdint>
#include <string_view>

namespace Hes::Delta
{

[[nodiscard]] HES_DELTA_API std::uint32_t    versionMajor() noexcept;
[[nodiscard]] HES_DELTA_API std::uint32_t    versionMinor() noexcept;
[[nodiscard]] HES_DELTA_API std::uint32_t    versionPatch() noexcept;
[[nodiscard]] HES_DELTA_API std::string_view versionString() noexcept;
[[nodiscard]] HES_DELTA_API std::uint64_t    featureSetHash() noexcept;

} // namespace Hes::Delta
