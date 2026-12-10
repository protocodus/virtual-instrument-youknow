#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

namespace youknow
{
// The Wright omega function: the y > 0 that solves y + ln y = v, the current
// of a resistor in series with an ideal exponential junction in units that
// never exponentiate the applied voltage. Newton in double precision: from
// y0 = e^v (v <= 1) or v - ln v (v > 1) the first step lands at or below the
// root and every later one climbs monotonically towards it, so the iterate
// never leaves y > 0; a dozen steps are far more than the quadratic tail
// needs. Below v of about -708.4, e^v underflows to 0, which is the root to
// double precision, and ln 0 would turn the step into NaN.
[[nodiscard]] inline double wrightOmega(double v) noexcept
{
    double y = v > 1.0 ? v - protocodus::dsp::math::Log(v) : protocodus::dsp::math::Exp(v);
    if (y == 0.0)
        return y;
    for (int iteration = 0; iteration < 12; ++iteration)
    {
        const double delta = (y + protocodus::dsp::math::Log(y) - v) * y / (y + 1.0);
        y -= delta;
        if (protocodus::dsp::math::Abs(delta) <= 1.0e-15 * y)
            break;
    }
    return y;
}
} // namespace youknow
