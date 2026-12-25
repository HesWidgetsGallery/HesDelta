#pragma once

#include <Hes/Delta/Config.h>
#include <Hes/Delta/Export.h>

extern "C" HES_DELTA_API void HES_DELTA_FEATURE_SET_SYMBOL() noexcept;

namespace Hes::Delta::Detail
{
inline void requireMatchingFeatureSetSymbol() noexcept
{
    HES_DELTA_FEATURE_SET_SYMBOL();
}
} // namespace Hes::Delta::Detail
