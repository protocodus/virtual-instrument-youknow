#pragma once

#include "ProtocodusDSP/Math/WrightOmega.h"

namespace youknow
{
// The Wright omega function: the y > 0 that solves y + ln y = v, the current
// of a resistor in series with an ideal exponential junction in units that
// never exponentiate the applied voltage. Delegates to ProtocodusDSP's
// hardened WrightOmega (handles NaN, +/-Inf, and DBL_MAX without overflow).
[[nodiscard]] inline double wrightOmega(double v) noexcept
{
    return protocodus::dsp::math::WrightOmega(v);
}
} // namespace youknow
