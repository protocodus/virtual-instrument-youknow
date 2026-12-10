#pragma once

#include "ProtocodusDSP/Math/Builtins.h"

#include <cstddef>
#include <cstdint>

namespace youknow
{
// Keep exactly std::isfinite's finite/nonfinite decision without libm calls:
// SDK 5's scalar runtime otherwise calls a full out-of-line fpclassify
// routine at each guarded VCF control node. IEEE binary32/binary64 encode
// infinities and all NaNs with the all-ones exponent, so the decision is read
// from the representation. __builtin_isfinite is not used: GCC and Clang lower
// it on x86 to a floating compare (ucomiss/ucomisd), which raises FE_INVALID
// on a signaling NaN. No input value, fallback or safety guard is changed.
[[nodiscard]] inline bool finiteValue(float value) noexcept
{
    return (protocodus::dsp::math::BitsOf(value) & 0x7f800000u) != 0x7f800000u;
}

[[nodiscard]] inline bool finiteValue(double value) noexcept
{
    return (protocodus::dsp::math::BitsOf(value) & 0x7ff0000000000000ull)
        != 0x7ff0000000000000ull;
}
} // namespace youknow
