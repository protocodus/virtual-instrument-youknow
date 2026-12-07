#pragma once

#include "ProtocodusDSP/Math/Builtins.h"

#include <cstddef>
#include <cstdint>

namespace youknow
{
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
