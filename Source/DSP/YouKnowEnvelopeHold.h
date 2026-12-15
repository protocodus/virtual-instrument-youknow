#pragma once

#include "ProtocodusDSP/Envelopes/AnalogAdsr.h"

namespace youknow
{
// IC26 C80..C87, '.01 x 8', followed by TL064 unity buffers. The six
// ENV/GATE channels precede (and are distinct from) each card's C58/Tr20.
// Roland JUNO-106 Service Notes, July 31 1984, module schematic p. 13.
// Delegates the switched-capacitor RC trajectory and exact one-pole response
// to ProtocodusDSP's RcSampleHold / RcHoldConfig / RcHoldTrajectory.
class EnvelopeHoldCircuit
{
public:
    static constexpr double capacitanceFarads = 10.0e-9;

    struct Configuration
    {
        double onResistanceOhms { 0.0 }; // required: zero is not a profile
        double inputBiasAmps { 0.0 }; // signed current leaving the hold, always
        double offLeakageAmps { 0.0 }; // additional current while inhibited
        double turnOffChargeCoulombs { 0.0 }; // signed charge entering on inhibit

        [[nodiscard]] protocodus::dsp::envelopes::RcHoldConfig toRcHoldConfig() const noexcept
        {
            return { capacitanceFarads, onResistanceOhms, inputBiasAmps,
                     offLeakageAmps, turnOffChargeCoulombs };
        }

        [[nodiscard]] bool valid() const noexcept
        {
            return toRcHoldConfig().Valid();
        }
    };

    // v(t) = constant + exponential*exp(-t/tau) + slope*t.
    struct Trajectory
    {
        double constant {}, exponential {}, slope {}, tau { 1.0 };

        [[nodiscard]] protocodus::dsp::envelopes::RcHoldTrajectory toRcHoldTrajectory() const noexcept
        {
            return { constant, exponential, slope, tau };
        }

        [[nodiscard]] double at(double seconds) const noexcept
        {
            return toRcHoldTrajectory().At(seconds);
        }

        // Exact response of an independent unit-gain one-pole to this input.
        [[nodiscard]] double throughOnePole(double initial, double seconds,
                                             double poleSeconds) const noexcept
        {
            return toRcHoldTrajectory().ThroughOnePole(initial, seconds, poleSeconds);
        }
    };

    void reset(double volts) noexcept { hold_.Reset(volts); }
    void select(double busVolts) noexcept { hold_.Select(busVolts); }
    void inhibit(const Configuration& configuration) noexcept
    {
        hold_.Inhibit(configuration.toRcHoldConfig());
    }
    [[nodiscard]] Trajectory trajectory(const Configuration& configuration) const noexcept
    {
        const auto t = hold_.Trajectory(configuration.toRcHoldConfig());
        return { t.constant, t.exponential, t.slope, t.tau };
    }
    void advance(const Trajectory& trajectory, double seconds) noexcept
    {
        hold_.Advance(trajectory.toRcHoldTrajectory(), seconds);
    }
    [[nodiscard]] double volts() const noexcept { return hold_.Volts(); }
    [[nodiscard]] bool selected() const noexcept { return hold_.Selected(); }

private:
    protocodus::dsp::envelopes::RcSampleHold hold_ {};
};
} // namespace youknow
