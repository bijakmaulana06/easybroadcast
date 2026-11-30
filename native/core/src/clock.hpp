#pragma once
#include <cstdint>
#include <functional>

namespace eb {

/// Wall-clock milliseconds since the Unix epoch. Injectable for deterministic tests.
using Clock = std::function<std::int64_t()>;

std::int64_t systemNowMs();

}  // namespace eb
