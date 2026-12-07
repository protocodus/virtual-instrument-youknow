#pragma once

#include "ProtocodusDSP/Math/Builtins.h"

#include <cstddef>
#include <cstdint>

namespace youknow
{
namespace finite_detail
{
// Object-representation copy via MemCopy (__builtin_memcpy on Clang/GCC) avoids
// an out-of-line memcpy call under -fno-builtin and performs no floating
// arithmetic, including on signaling NaNs.
template <typename Bits, typename Value>
[[nodiscard]] inline Bits representation(const Value& value) noexcept
{
    static_assert(sizeof(Bits) == sizeof(Value));
    Bits result {};
    protocodus::dsp::math::MemCopy(&result, &value, sizeof(result));
    return result;
}
}

// Keep exactly std::isfinite's finite/nonfinite decision without libm calls:
// SDK 5's scalar runtime otherwise calls a full out-of-line fpclassify
// routine at each guarded VCF control node. ProtocodusDSP's IsFinite uses
// __builtin_isfinite inline (no floating exception on quiet/signaling payloads
// under strict FP; no input value, fallback or safety guard is changed).
[[nodiscard]] inline bool finiteValue(float value) noexcept
{
    return protocodus::dsp::math::IsFinite(value);
}

[[nodiscard]] inline bool finiteValue(double value) noexcept
{
    return protocodus::dsp::math::IsFinite(value);
}
} // namespace youknow
