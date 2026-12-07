#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <array>

namespace youknow
{
// Roland JUNO-106 module board, Service Notes p. 13:
// https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=13
// CV -- R106 10k -- C58 node -- R105 22k -- Tr20 emitter; base grounded.
// The previous fixed (10k || 22k)*C58 pole assumes zero transistor incremental
// resistance. At low current the actual resistance Vt/I cannot be neglected.
// This solver retains the existing voice VCA's ideal-junction/knee prior;
// it introduces no newly fitted transistor parameter or BA662 gain claim.
class VcaControlCircuit
{
public:
    static constexpr double inputOhms = 10000.0;
    static constexpr double emitterOhms = 22000.0;
    static constexpr double capacitanceFarads = 0.1e-6;
    static constexpr int tableSteps = 4096;

    // The embedded target loads the same solved data as immutable chip data.
    constexpr VcaControlCircuit(
        const std::array<double, tableSteps + 1>& charge,
        const std::array<double, tableSteps + 1>& differential,
        double kneeRegionEnd, double kneeStep) noexcept
        : charge_(charge), differential_(differential),
          kneeRegionEnd_(kneeRegionEnd), kneeStep_(kneeStep)
    {
    }

    VcaControlCircuit(double thermalVolts, double spanVolts, double knee) noexcept
        : kneeRegionEnd_(knee + 8.0 * thermalVolts / spanVolts),
          kneeStep_(0.5 * thermalVolts / spanVolts)
    {
        const double scale = spanVolts / thermalVolts;
        for (int index = 0; index <= tableSteps; ++index)
        {
            const double u = static_cast<double>(index) / tableSteps;
            const double v = (u - knee) * scale;
            double y = v > 1.0 ? v - protocodus::dsp::math::Log(v) : protocodus::dsp::math::Exp(v);
            for (int iteration = 0; iteration < 12; ++iteration)
            {
                const double delta = (y + protocodus::dsp::math::Log(y) - v) * y / (y + 1.0);
                y -= delta;
                if (protocodus::dsp::math::Abs(delta) <= 1.0e-15 * y)
                    break;
            }
            const double current = y * thermalVolts / (inputOhms + emitterOhms);
            // q is C58 voltage/span, apart from the constant +0.26V standoff.
            // u is the equivalent settled CV coordinate used by the unchanged
            // VoiceVcaControlLaw. This mapping preserves its exact DC gain.
            charge_[static_cast<std::size_t>(index)] = u - inputOhms * current / spanVolts;
            differential_[static_cast<std::size_t>(index)] =
                1.0 - inputOhms / (inputOhms + emitterOhms) * y / (1.0 + y);
        }
    }

    [[nodiscard]] double capacitorCoordinate(double control) const noexcept
    {
        return interpolate(control).value;
    }

    // q'(u) du/dt = (target-u)/(R106*C58), with q' in [22/32,1].
    // Fixed-cost RK4 uses the tabulated analytic differential, avoiding a
    // transistor solve or exponential in the callback. Engine intervals are
    // <=1/8000s: dt/tau <=0.182, inside its stable monotone operating range.
    // Fractional converter writes split the interval at their actual event.
    [[nodiscard]] double advance(double control, double target, double seconds) const noexcept
    {
        if (!(seconds > 0.0) || control == target)
            return control;
        // A large upward CV write can cross the narrow transistor knee in
        // one sample despite the RC itself being slow. Eight bounded local
        // substeps resolve that crossing; ordinary intervals keep one RK4
        // step. The trigger is expressed in thermal-voltage units, not tuned
        // to an audio reference. No unbounded adaptive work occurs here.
        const int steps = control < kneeRegionEnd_ && target > control
            && seconds * (target - control) / (inputOhms * capacitanceFarads) > kneeStep_
                ? 8 : 1;
        for (int step=0;step<steps;++step)
            control=advanceRk4(control,target,seconds/steps);
        return control;
    }

    // The upstream 10 nF comparison hold is a time-varying source. Sample
    // its exact trajectory at every RK stage; freezing it at the beginning
    // or endpoint would erase or anticipate its acquisition interval.
    // Preserve this solver's calibrated 0..1 domain. An upstream capacitor
    // can retain voltages outside it; clamping here is a model boundary,
    // not a claim about the original circuit's analog overrange response.
    template <class Drive>
    [[nodiscard]] double advanceDriven(double control, double seconds,
                                       const Drive& drive, int steps) const noexcept
    {
        const double dt = seconds / steps;
        const auto derivative = [this](double u, double target) {
            const double position = protocodus::dsp::math::Clamp(u, 0.0, 1.0) * tableSteps;
            const auto index = static_cast<std::size_t>(protocodus::dsp::math::Min(
                static_cast<int>(position), tableSteps - 1));
            const double slope = differential_[index]
                + (position - static_cast<double>(index))
                    * (differential_[index + 1] - differential_[index]);
            return (protocodus::dsp::math::Clamp(target, 0.0, 1.0) - u)
                / (inputOhms * capacitanceFarads * slope);
        };
        for (int step = 0; step < steps; ++step)
        {
            const double t = step * dt;
            const double a = derivative(control, drive(t));
            const double b = derivative(control + dt * a * 0.5, drive(t + dt * 0.5));
            const double c = derivative(control + dt * b * 0.5, drive(t + dt * 0.5));
            const double d = derivative(control + dt * c, drive(t + dt));
            control = protocodus::dsp::math::Clamp(control + dt * (a + 2.0 * b + 2.0 * c + d) / 6.0,
                                 0.0, 1.0);
        }
        return control;
    }

private:
    [[nodiscard]] double advanceRk4(double control, double target, double seconds) const noexcept
    {
        const double u0 = protocodus::dsp::math::Clamp(control, 0.0, 1.0);
        target = protocodus::dsp::math::Clamp(target, 0.0, 1.0);
        if (protocodus::dsp::math::Abs(target - u0) < 1.0e-14)
            return target;
        const auto derivative = [this,target](double u) {
            const double position=protocodus::dsp::math::Clamp(u,0.0,1.0)*tableSteps;
            const auto index=static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(position),tableSteps-1));
            const double slope=differential_[index]+(position-static_cast<double>(index))
                *(differential_[index+1]-differential_[index]);
            return (target-u)/(inputOhms*capacitanceFarads*slope);
        };
        const double a=derivative(u0);
        const double b=derivative(u0+seconds*a*0.5);
        const double c=derivative(u0+seconds*b*0.5);
        const double d=derivative(u0+seconds*c);
        return protocodus::dsp::math::Clamp(u0+seconds*(a+2.0*b+2.0*c+d)/6.0,
                          protocodus::dsp::math::Min(u0,target),protocodus::dsp::math::Max(u0,target));
    }

    struct Sample { double value; double slope; };
    [[nodiscard]] Sample interpolate(double control) const noexcept
    {
        const double position = protocodus::dsp::math::Clamp(control, 0.0, 1.0) * tableSteps;
        const auto index = static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(position), tableSteps - 1));
        const double difference = charge_[index + 1] - charge_[index];
        return { charge_[index] + (position - static_cast<double>(index)) * difference,
                 difference * tableSteps };
    }
    std::array<double, tableSteps + 1> charge_ {};
    std::array<double, tableSteps + 1> differential_ {};
    double kneeRegionEnd_;
    double kneeStep_;
};
} // namespace youknow
