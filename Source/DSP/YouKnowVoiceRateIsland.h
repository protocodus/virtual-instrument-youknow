#pragma once

#include "ProtocodusDSP/Oversampling/RateIsland.h"
#include "YouKnowVoiceVcaAntialias.h"

#include <array>
#include <cstdint>

namespace youknow
{
// Transport for a stateful voice circuit inside the existing VCA FIR pair.
// The interpolation midpoint is 24 input samples old; decimation supplies
// the other 24 samples of the already reported 48-sample roundtrip delay.
// Moving a circuit inside this pair must also move its control timestamps.
// No component law, physical smoothing, noise density or extra delay lives
// here. The caller owns the circuit and its rate-dependent coefficients.
//
// A context describes the physical interval ending at its input frame. The
// phase-zero callback ends the last quarter/half of that delayed interval;
// subsequent callbacks occupy the NEXT interval. Treating all phases as
// belonging to the delayed frame would put converter events one frame late.
// The existing seven-node VCF trajectory can therefore be retained in Context
// and evaluated on [begin,end] without flattening it into a current endpoint.
template <class Context>
struct VoiceRateIsland
{
    using Ring = protocodus::dsp::oversampling::ContextRing<Context, VoiceVcaAntialias::delaySamples>;
    static constexpr int lookBack = Ring::kLookBack;
    // Only the 24-frame interpolation delay plus adjacent endpoints is
    // required for controls. Reusing the audio ring's 64 slots would double
    // every voice's context storage for no chronology benefit.
    static constexpr int ringSize = Ring::kRingSize;
    static_assert(ringSize > lookBack + 1);

    struct Interval : Ring::Interval
    {
        [[nodiscard]] double interpolate(double before, double after) const noexcept
        { return this->Interpolate(before, after); }
    };

    // Numerical context history is deliberately separate from physical
    // capacitor state. A zero-gain rate rebuild resets this history and the
    // FIR, while the caller retains/re-times its actual circuit state.
    void reset(const Context& prehistory = {}) noexcept
    {
        ring_.Reset(prehistory);
    }

    void writeContext(const Context& context) noexcept
    {
        ring_.Write(context);
    }
    void advanceFrame() noexcept { ring_.AdvanceFrame(); }
    [[nodiscard]] std::int64_t frames() const noexcept { return ring_.Frames(); }
    [[nodiscard]] Interval intervalFor(int factor, int phase) const noexcept
    {
        const auto iv = ring_.IntervalFor(factor, phase);
        return { iv.previous, iv.current, iv.begin, iv.end, iv.factor, iv.frame, iv.phase };
    }
    [[nodiscard]] const Context& latestContext() const noexcept
    {
        return ring_.IntervalFor(1, 0).previous;
    }

    template <class Process>
    [[nodiscard]] float process(float input, const Context& context,
        const VoiceVcaAntialias::Kernel& kernel,
        VoiceVcaAntialias& transport, Process&& circuit) noexcept
    {
        // Gain is owned by circuit(), so this transport's otherwise delayed
        // gain must be unity even during FIR priming. Zero gain history would
        // apply a second, unrelated startup envelope to the circuit output.
        if (ring_.Frames() == 0)
            transport.gainPrehistory = 1.0f;
        writeContext(context);
        int phase = 0;
        const auto shape = [&](float reconstructed) noexcept {
            const auto iv = ring_.IntervalFor(kernel.factor, phase++);
            const Interval interval {
                iv.previous, iv.current, iv.begin, iv.end, iv.factor, iv.frame, iv.phase
            };
            return circuit(reconstructed, interval);
        };
        // Gain and all output-current sources belong in circuit(), after
        // its stateful VCF/C59 solve and before this shared decimation FIR.
        // Keeping the existing transport also retains its exact tap/order
        // conventions; the disabled engine path need not change at all.
        const float output = transport.process(input, 1.0f, kernel, shape);
        ring_.AdvanceFrame();
        return output;
    }

private:
    Ring ring_ {};
};
} // namespace youknow
