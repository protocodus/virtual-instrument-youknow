#pragma once

#include "ProtocodusDSP/Math/Builtins.h"

namespace youknow
{
// Keep exactly std::isfinite's finite/nonfinite decision without libm calls or
// signaling-NaN FE_INVALID traps via ProtocodusDSP's bit-level IsFinite.
[[nodiscard]] inline bool finiteValue(float value) noexcept
{
    return protocodus::dsp::math::IsFinite(value);
}

[[nodiscard]] inline bool finiteValue(double value) noexcept
{
    return protocodus::dsp::math::IsFinite(value);
}
} // namespace youknow
