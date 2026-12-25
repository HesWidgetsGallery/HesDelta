#pragma once

#include <Hes/Delta/Core/Error.h>

#include <expected>

namespace Hes::Delta
{

template <typename T>
using Result = std::expected<T, Error>;

} // namespace Hes::Delta
