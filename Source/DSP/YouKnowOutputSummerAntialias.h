#pragma once

#include "YouKnowVoiceVcaAntialias.h"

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
        lastLeftInput_ = 0.0f;
    }

    void clear() noexcept
    {
        island_.Clear();
        contextRing_.Reset();
        lastLeftInput_ = 0.0f;
    }

    [[nodiscard]] float lastLeftInput() const noexcept { return lastLeftInput_; }
    [[nodiscard]] std::int64_t frames() const noexcept { return contextRing_.Frames(); }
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
        const auto out = island_.Process(
            protocodus::dsp::math::Double2::Of(static_cast<double>(l), static_cast<double>(r)),
            kernel,
            [&](protocodus::dsp::math::Double2 sample, int) noexcept {
                const float sl = shape(static_cast<float>(sample[0]));
                const float sr = shape(static_cast<float>(sample[1]));
                return protocodus::dsp::math::Double2::Of(
                    static_cast<double>(sl), static_cast<double>(sr));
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
    float lastLeftInput_ {};
};
}
