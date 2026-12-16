#pragma once

#include "YouKnowVoiceVcaAntialias.h"

#include <type_traits>

namespace youknow
{
// Roland JUNO-106 jack-board IC6, TA75558S, p15. Its existing static
// clipping policy expands bandwidth before the sourced slew/GBW response.
// Direct evaluation on a coarse grid folds ultrasonic harmonics into audio;
// the physical 3MHz/noise-gain pole cannot remove already-folded components.
// https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15
// https://datasheet.datasheetarchive.com/originals/scans/Scans-99/DSAIHSC000102822.pdf#page=3
// Numerical reconstruction/antialiasing, not a different analogue knee:
// https://www.dafx.de/paper-archive/2016/dafxpapers/20-DAFx-16_paper_41-PN.pdf
//
// Reuse the separately qualified polyphase kernel (4x/2x/direct, 48 input
// samples roundtrip). L/R retain independent histories. The wet-switch
// conductance belongs to this SAME delayed IC6 timestamp: downstream noise
// gain, bandwidth and resistor-power selection must not see a future gate.
// Context delay is numerical, not another transistor/RC switching delay.
// Product/reference selection is diagnostic, not a host/preset control.
// Changing it resets FIR/context and latency padding, like the VCA selector;
// the disabled path incurs no reconstruction cost. Live quality changes reset
// numerical state at the engine's existing zero-gain rebuild boundary.
struct OutputSummerAntialias
{
    struct Context { double wetRatio {}; bool wetConnected {}; };
    struct Result { float left {}, right {}; Context context {}; };
    using Island = protocodus::dsp::oversampling::RateIsland<
        protocodus::dsp::math::Double2,
        VoiceVcaAntialias::delaySamples,
        VoiceVcaAntialias::maximumFactor>;
    using ContextRing = protocodus::dsp::oversampling::ContextRing<
        Context, 2 * VoiceVcaAntialias::delaySamples>;

    void reset() noexcept
    {
        island_.Reset();
        contextRing_.Reset();
        oversampledFrames_ = 0;
        lastLeftInput_ = 0.0f;
    }

    void clear() noexcept
    {
        island_.Clear();
        contextRing_.Reset();
        oversampledFrames_ = 0;
        lastLeftInput_ = 0.0f;
    }

    [[nodiscard]] float lastLeftInput() const noexcept { return lastLeftInput_; }
    [[nodiscard]] std::int64_t frames() const noexcept { return contextRing_.Frames(); }
    [[nodiscard]] int oversampledFrames() const noexcept { return oversampledFrames_; }
    [[nodiscard]] int writeCursor() const noexcept
    {
        return static_cast<int>(contextRing_.Frames() & (ContextRing::kRingSize - 1));
    }

    template<class Shape>
    [[nodiscard]] Result process(float l, float r, Context context,
        const VoiceVcaAntialias::Kernel& kernel, Shape&& shape) noexcept
    {
        lastLeftInput_ = l;
        contextRing_.Write(context);
        const auto delayed = contextRing_.IntervalFor(kernel.factor, 0).current;
        contextRing_.AdvanceFrame();
        if (kernel.factor <= 1)
            return { static_cast<float>(shape(l)), static_cast<float>(shape(r)), delayed };

        // Match VoiceVcaAntialias::process(x, 1.0f, ...) startup gain history:
        // zero prehistory ramps linearly to unity across lookBack..lookBack+1.
        if (oversampledFrames_ < VoiceVcaAntialias::inputRingSize)
            ++oversampledFrames_;
        constexpr int lookBack = VoiceVcaAntialias::delaySamples / 2;
        const double g0 = oversampledFrames_ > lookBack ? 1.0 : 0.0;
        const double g1 = oversampledFrames_ > (lookBack - 1) ? 1.0 : 0.0;
        const auto out = island_.Process(
            protocodus::dsp::math::Double2::Of(static_cast<double>(l), static_cast<double>(r)),
            kernel,
            [&](protocodus::dsp::math::Double2 sample, int phase) noexcept {
                const double fraction =
                    static_cast<double>(phase) / static_cast<double>(kernel.factor);
                const double g = g0 + fraction * (g1 - g0);
                if constexpr (std::is_invocable_v<Shape&, protocodus::dsp::math::Double2>)
                {
                    const auto rounded = protocodus::dsp::math::Double2::Of(
                        static_cast<double>(static_cast<float>(sample[0])),
                        static_cast<double>(static_cast<float>(sample[1])));
                    const auto shaped = shape(rounded);
                    const float sl = static_cast<float>(
                        static_cast<double>(static_cast<float>(shaped[0])) * g);
                    const float sr = static_cast<float>(
                        static_cast<double>(static_cast<float>(shaped[1])) * g);
                    return protocodus::dsp::math::Double2::Of(
                        static_cast<double>(sl), static_cast<double>(sr));
                }
                else
                {
                    const float sl = static_cast<float>(shape(static_cast<float>(sample[0])) * g);
                    const float sr = static_cast<float>(shape(static_cast<float>(sample[1])) * g);
                    return protocodus::dsp::math::Double2::Of(
                        static_cast<double>(sl), static_cast<double>(sr));
                }
            });
        return { static_cast<float>(out[0]), static_cast<float>(out[1]), delayed };
    }

    template<class Shape>
    [[nodiscard]] Result processStereo(float l, float r, Context context,
        const VoiceVcaAntialias::Kernel& kernel, Shape&& shape) noexcept
    {
        return process(l, r, context, kernel, shape);
    }

private:
    Island island_ {};
    ContextRing contextRing_ {};
    int oversampledFrames_ {};
    float lastLeftInput_ {};
};
}
