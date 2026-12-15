#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <array>
#include <cstddef>
#include "YouKnowCompatibility.h"
#include "YouKnowWrightOmega.h"

namespace youknow
{

// SUB LEVEL -> diode-gated current, with a reference-unit aggregate calibration.
// Roland's module-board p.13 gives R102 33k + R101 27k + D6 feeding WAVE.
// With a settled WAVE bias and a forward silicon junction, subtracting the
// full-current operating point eliminates the unknown bias and saturation
// current: V - Vfull = S*(j - 1) + Vt*log(j), j = I/Ifull, S = R*Ifull.
// This is a resistor plus diode law, not a fitted generic transfer curve.
//
// Original MC5534A DCOs in Juno-106 #439522 (Borish replacement VCF/VCA cards):
// https://github.com/kayrockscreenprinting/ultramaster_kr106/issues/44#issuecomment-4207426790
// https://lewisfrancis.com/nwio/osc_test_bip.aif
// https://kayrock.org/kr106/osc_test.mid
// The exact MIDI steps SUB 0,13,25,38,51,64,76,89,102,114,127 at 8..28s,
// with saw/pulse/noise off, fixed gate/level, cutoff open and chorus off.
// Tools/AnalyzeSubMixerCalibration.py hashes the artifacts, estimates each
// fundamental independently, normalizes by byte127, and fits S using ONLY
// alternating interior bytes25,51,76,102. Vt=26mV stays the existing nominal
// silicon prior; it is not fitted. Other interior bytes are held out.
//
// S is the ONLY calibrated aggregate. It does not identify WAVE impedance,
// bias, D6 Is, collector voltage or a population distribution. In particular
// the fully coupled model still requires those readings. Full-level source
// balance stays at the separately calibrated/voiced subMixVolts coordinate.
class SubLevelDiodeLaw
{
public:
    static constexpr double fullScaleVolts = 10.0 * 4064.0 / 4096.0;
    static constexpr double junctionSlopeVolts = 0.026;
    static constexpr double referenceSeriesSpanVolts = 8.896019223386196;
    static constexpr int tableSteps = 4096;

    // Forward current of a resistor followed by an ideal exponential junction.
    // The reference is a declared forward operating point, not an independently
    // identified 1SS133 saturation current. Solve y + log(y) = z with
    // y=R*I/Vt; this avoids exponentiating the full applied voltage.
    struct ForwardCurrentCoefficients
    {
        double resistanceOhms {};
        double slopeVolts {};
        double referenceDropVolts {};
        double logScale {};
    };

    [[nodiscard]] static ForwardCurrentCoefficients prepareForwardCurrent(
        double resistanceOhms, double slopeVolts, double referenceAmps,
        double referenceDropVolts) noexcept
    {
        const double scale = resistanceOhms * referenceAmps / slopeVolts;
        return { resistanceOhms, slopeVolts, referenceDropVolts, protocodus::dsp::math::Log(scale) };
    }

    [[nodiscard]] static double forwardCurrent(double voltage,
        const ForwardCurrentCoefficients& coefficients) noexcept
    {
        if (!protocodus::dsp::math::IsFinite(voltage)
            || !protocodus::dsp::math::IsFinite(coefficients.slopeVolts)
            || !(coefficients.slopeVolts > 0.0)
            || !protocodus::dsp::math::IsFinite(coefficients.resistanceOhms)
            || !(coefficients.resistanceOhms > 0.0)
            || !protocodus::dsp::math::IsFinite(coefficients.logScale)
            || !protocodus::dsp::math::IsFinite(coefficients.referenceDropVolts))
            return 0.0;
        const double z = coefficients.logScale
            + (voltage - coefficients.referenceDropVolts) / coefficients.slopeVolts;
        if (!protocodus::dsp::math::IsFinite(z))
            return 0.0;
        double y = z > 1.0 ? z - protocodus::dsp::math::Log(z) : protocodus::dsp::math::Exp(z);
        // e^z underflows to 0 below z of about -708.4: no current to double
        // precision, and ln 0 would turn the Newton step into NaN.
        if (y == 0.0)
            return 0.0;
        for (int iteration = 0; iteration < 12; ++iteration)
        {
            const double delta = y > 1.0e100
                ? (y + protocodus::dsp::math::Log(y) - z) / (1.0 + 1.0 / y)
                : (y + protocodus::dsp::math::Log(y) - z) * y / (y + 1.0);
            y -= delta;
            if (inlineAbs(delta) <= 1.0e-14 * y)
                break;
        }
        return y * coefficients.slopeVolts / coefficients.resistanceOhms;
    }

    // Fast log-current forward solver for audio-rate CoupledSubMixer loops,
    // avoiding the 12-iteration loop+Log via closed-form asymptotic/series tails.
    [[nodiscard]] static inline double forwardCurrentFast(double voltage,
        const ForwardCurrentCoefficients& coefficients) noexcept
    {
        if (!protocodus::dsp::math::IsFinite(voltage)
            || !protocodus::dsp::math::IsFinite(coefficients.slopeVolts)
            || !(coefficients.slopeVolts > 0.0)
            || !protocodus::dsp::math::IsFinite(coefficients.resistanceOhms)
            || !(coefficients.resistanceOhms > 0.0)
            || !protocodus::dsp::math::IsFinite(coefficients.logScale)
            || !protocodus::dsp::math::IsFinite(coefficients.referenceDropVolts))
            return 0.0;
        const double z = coefficients.logScale
            + (voltage - coefficients.referenceDropVolts) / coefficients.slopeVolts;
        if (!protocodus::dsp::math::IsFinite(z))
            return 0.0;
        double y;
        if (z <= -16.0 && z >= -745.0)
        {
            const double e = protocodus::dsp::math::Exp(z);
            if (e == 0.0)
                return 0.0;
            y = e * (1.0 - e * (1.0 - 1.5 * e));
        }
        else if (z >= 40.0 && z < 1.0e100)
        {
            const double l = protocodus::dsp::math::Log(z);
            const double lOverZ = l / z;
            const double y0 = z - l + lOverZ;
            const double t = (l - lOverZ) / z;
            const double t2 = t * t;
            const double t4 = t2 * t2;
            const double p01 = 1.0 + 0.5 * t;
            const double p23 = (1.0 / 3.0) + 0.25 * t;
            const double p45 = 0.2 + (1.0 / 6.0) * t;
            const double p67 = (1.0 / 7.0) + 0.125 * t;
            const double ln1mt = -t * ((p01 + t2 * p23) + t4 * (p45 + t2 * p67));
            const double res = (y0 - z) + l + ln1mt;
            y = y0 - res * (y0 / (y0 + 1.0));
            if (z < 180.0)
            {
                const double res2 = y + protocodus::dsp::math::Log(y) - z;
                y -= res2 * (y / (y + 1.0));
            }
        }
        else
        {
            if (z > 1.5)
            {
                const double l = protocodus::dsp::math::Log(z);
                y = z - l + l / z;
            }
            else
            {
                const double e = protocodus::dsp::math::Exp(z);
                if (e == 0.0)
                    return 0.0;
                y = e / (1.0 + e);
            }
            for (int iteration = 0; iteration < 12; ++iteration)
            {
                const double delta = y > 1.0e100
                    ? (y + protocodus::dsp::math::Log(y) - z) / (1.0 + 1.0 / y)
                    : (y + protocodus::dsp::math::Log(y) - z) * y / (y + 1.0);
                y -= delta;
                if (inlineAbs(delta) <= 1.0e-14 * y)
                    break;
            }
        }
        return y * coefficients.slopeVolts / coefficients.resistanceOhms;
    }

    [[nodiscard]] static inline double forwardCurrentFast(double voltage, double resistanceOhms,
        double slopeVolts, double referenceAmps, double referenceDropVolts) noexcept
    {
        return forwardCurrentFast(voltage, prepareForwardCurrent(resistanceOhms,
            slopeVolts, referenceAmps, referenceDropVolts));
    }

    [[nodiscard]] static double forwardCurrent(double voltage, double resistanceOhms,
        double slopeVolts, double referenceAmps, double referenceDropVolts) noexcept
    {
        return forwardCurrent(voltage, prepareForwardCurrent(resistanceOhms,
            slopeVolts, referenceAmps, referenceDropVolts));
    }

    [[nodiscard]] static double exactGain(double control) noexcept
    {
        if (!(control > 0.0))
            return 0.0;
        if (control >= 1.0)
            return 1.0;
        const double scale = referenceSeriesSpanVolts / junctionSlopeVolts;
        const double z = protocodus::dsp::math::Log(scale)
            + (fullScaleVolts * (control - 1.0) + referenceSeriesSpanVolts)
                / junctionSlopeVolts;
        return wrightOmega(z) / scale;
    }

    [[nodiscard]] static const std::array<float, tableSteps + 1>& table() noexcept
    {
#if defined(YOUKNOW_EMBEDDED_TARGET)
        static constexpr std::array<float, tableSteps + 1> values =
#include "FrozenTables/SubLevel.inc"
;
#else
        static const auto values = [] {
            std::array<float, tableSteps + 1> result {};
            for (int i = 0; i <= tableSteps; ++i)
                result[static_cast<std::size_t>(i)] = static_cast<float>(
                    exactGain(static_cast<double>(i) / tableSteps));
            return result;
        }();
#endif
        return values;
    }

    [[nodiscard]] static float gain(double control) noexcept
    {
        if (!(control > 0.0))
            return 0.0f;
        if (control >= 1.0)
            return 1.0f;
        const double position = control * tableSteps;
        const auto index = static_cast<std::size_t>(position);
        const auto& values = table();
        return values[index] + static_cast<float>(position - static_cast<double>(index))
            * (values[index + 1] - values[index]);
    }
};

} // namespace youknow
