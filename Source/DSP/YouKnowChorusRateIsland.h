#pragma once

#include "YouKnowChorus.h"
#include "YouKnowOutputSummerAntialias.h"

namespace youknow
{
// The low-grid pre-BBD bilinear approximation changes the drawn filter's
// response (at48k, about-3.25dB at12k). Run the existing physical chorus and
// IC6 static law on the existing output-summer reconstruction grid instead.
// No analogue values, delay coordinates or BBD clock rates change.
// Holters/Parker2018,sections3-4 explain why the surrounding physical filters
// and sufficient numerical sampling are needed to preserve BBD aliasing
// without adding numerical aliases:
// https://www.dafx.de/paper-archive/2018/papers/DAFx2018_paper_12.pdf
//
// One mono interpolator and two output decimators replace the former stereo
// IC6-only island. The qualified VoiceVcaAntialias kernel still contributes
// exactly48 parent samples:24 before the physical process,24 after it.
// Commands are held at the SAME reconstructed timestamp as their input.
// Gate/loading context follows only the24-sample output half afterwards.
// Firmware CPUs and converter events never execute in these local substeps.
struct ChorusRateIsland
{
    using Context = OutputSummerAntialias::Context;
    using Result = OutputSummerAntialias::Result;
    using Kernel = VoiceVcaAntialias::Kernel;
    static constexpr int halfDelay = VoiceVcaAntialias::delaySamples / 2;
    static constexpr int inputSize = VoiceVcaAntialias::inputRingSize;
    static constexpr int outputSize = VoiceVcaAntialias::outputRingSize;
    [[nodiscard]] static int factorForRate(double parentRate, int globalFactor,
                                           bool halved = false, int minimumFactor = 1) noexcept
    {
        // Reuse the chorus support grids prepared off the audio thread at
        // host x {f, 2f, 4f}, f the engine's minimum running factor
        // (Chorus::prepareSupportRates), so no grid is ever solved in a
        // callback. A global factor g >= f leaves 4f/g of them. Under the
        // product's internal-rate floor f puts the host at 44.1 kHz or more
        // (or 4x), which is all the voice FIR law needs, so the product never
        // falls back. The raw engine (f = 1) keeps the complete legacy
        // chorus/IC6 path where a low host's grid is missing: reducing the
        // shared factor would also reduce IC6's existing AA. The halved
        // (CircuitRate::Normal) law lands on the next prepared grid down, so
        // it never needs a support cache Max lacks.
        const int needed=VoiceVcaAntialias::factorForRate(parentRate,halved);
        const int available=std::max(1,4*std::max(1,minimumFactor)/std::max(1,globalFactor));
        return needed<=available ? needed : 1;
    }
    [[nodiscard]] static Kernel prepare(double parentRate, int globalFactor,
                                        bool halved = false, int minimumFactor = 1) noexcept
    {
        // The qualified FIR depends only on its integer factor.
        const int factor = factorForRate(parentRate, globalFactor, halved, minimumFactor);
        return Kernel::PrepareFactor(factor);
    }
    struct Controls
    {
        ChorusMode mode { ChorusMode::Off };
        ChorusMode hardwareMode { ChorusMode::Off };
        ChorusTimingProfile timing { ChorusTimingProfile::Shipping };
        float noise {}, calibration {1};
        float transferFraction {}, transferCorrelation {1};
        float stereoSide {};
        bool narrow {}, muteDrive {}, clockMute {}, finiteMute {}, correlatedNoise {}, finiteTr5 {};
        bool continuousMuteLoading {};
        bool clockSourceSpread {}, inverterSpread {}, largeSignalWetSwitch {};
        bool summerLegSpread {}, clockDependentHiss {}, measuredModeHiss {},
             clockFeedthrough {}, measuredLineBalance {}, monoWet {};
    };
    using Island = protocodus::dsp::oversampling::RateIsland<
        protocodus::dsp::math::Double2,
        VoiceVcaAntialias::delaySamples,
        VoiceVcaAntialias::maximumFactor>;
    using ControlsRing = protocodus::dsp::oversampling::ContextRing<
        Controls, VoiceVcaAntialias::delaySamples>;
    using ContextRing = protocodus::dsp::oversampling::ContextRing<
        Context, VoiceVcaAntialias::delaySamples>;

    void reset() noexcept
    {
        island_.Reset();
        controlsRing_.Reset();
        contextsRing_.Reset();
        priming_ = 0;
    }
    void clear() noexcept
    {
        island_.Clear();
        controlsRing_.Reset();
        contextsRing_.Reset();
        priming_ = 0;
    }
    void resetWarm(const Controls& current) noexcept
    {
        // A live quality rebuild preserves physical time. Its empty numerical
        // history is covered by the existing zero-gain fade, not by stopping
        // the analogue clock for another24 input samples.
        island_.Reset();
        controlsRing_.Reset(current);
        contextsRing_.Reset();
        priming_ = halfDelay;
    }
    [[nodiscard]] int inputCursor() const noexcept
    {
        return static_cast<int>(controlsRing_.Frames() & (ControlsRing::kRingSize - 1));
    }

    template<class Process>
    [[nodiscard]] Result processWith(float input, const Controls& control,
        const Kernel& kernel, Process&& process) noexcept
    {
        if (kernel.factor == 1) return process(input, control);
        controlsRing_.Write(control);
        Controls delayedControl = controlsRing_.IntervalFor(kernel.factor, 0).current;
        // Zero history before the first input is not physical elapsed time.
        // Wait for timestamp0 before advancing the free-running chorus. This
        // keeps a cold A/B's LFO/clock chronology aligned after its FIR delay.
        const bool ready = priming_ >= halfDelay;
        if (!ready) ++priming_;
        Context context {};
        const auto out = island_.Process(
            protocodus::dsp::math::Double2::Of(
                static_cast<double>(input), static_cast<double>(control.stereoSide)),
            kernel,
            [&](protocodus::dsp::math::Double2 reconstructed, int phase) noexcept {
                if (!ready)
                {
                    if (phase == 0) context = {};
                    return protocodus::dsp::math::Double2::Splat(0.0);
                }
                delayedControl.stereoSide = static_cast<float>(reconstructed[1]);
                const auto produced = process(
                    static_cast<float>(reconstructed[0]), delayedControl);
                // The decimator's centre is its phase-zero output sample.
                if (phase == 0) context = produced.context;
                return protocodus::dsp::math::Double2::Of(
                    static_cast<double>(produced.left),
                    static_cast<double>(produced.right));
            });
        controlsRing_.AdvanceFrame();
        contextsRing_.Write(context);
        const auto delayedContext = contextsRing_.IntervalFor(kernel.factor, 0).current;
        contextsRing_.AdvanceFrame();
        return { static_cast<float>(out[0]), static_cast<float>(out[1]), delayedContext };
    }

private:
    Island island_ {};
    ControlsRing controlsRing_ {};
    ContextRing contextsRing_ {};
    int priming_ {};

public:

    template<class Clip>
    [[nodiscard]] Result process(float input, const Controls& control,
        const Kernel& kernel, Chorus& chorus, Clip&& clip) noexcept
    {
        return processWith(input,control,kernel,[&](float drive,const Controls& c) {
            Result result {};
            chorus.setHardwareModeSelection(c.hardwareMode);
            chorus.process(drive,c.mode,c.noise,result.left,result.right,c.calibration,
                c.narrow,c.muteDrive,true,c.timing,c.clockMute,c.finiteMute,
                c.correlatedNoise,c.transferFraction,c.transferCorrelation,c.finiteTr5,
                c.continuousMuteLoading,c.clockSourceSpread,c.inverterSpread,
                c.largeSignalWetSwitch,c.summerLegSpread,c.clockDependentHiss,
                c.measuredModeHiss,c.clockFeedthrough,c.measuredLineBalance,c.monoWet);
            if (c.stereoSide != 0.0f)
            {
                const float drySide = Chorus::dryMixGain * c.stereoSide;
                result.left += drySide;
                result.right -= drySide;
            }
            const auto leftKey=bitCast<std::uint32_t>(result.left);
            const auto rightKey=bitCast<std::uint32_t>(result.right);
            result.left=clip(result.left);
            result.right=leftKey==rightKey ? result.left : clip(result.right);
            result.context={chorus.wetInputConductanceRatio(),chorus.isWetInputConnected()};
            return result;
        });
    }
};
} // namespace youknow
