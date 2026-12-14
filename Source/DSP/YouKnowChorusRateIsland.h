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
        // The qualified FIR depends only on its integer factor; these rates
        // select the same normalized prototype without changing its cutoff.
        const int factor=factorForRate(parentRate,globalFactor,halved,minimumFactor);
        return VoiceVcaAntialias::prepare(factor==4?48000.0:factor==2?96000.0:192000.0);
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
    // Mirrored rings, as VoiceVcaAntialias keeps them: each write lands at
    // [cursor] and [cursor + size], so the FIR taps read one contiguous
    // window ending at [cursor + size] without a wrap mask per tap. Every
    // entry is a float sample held exactly as a double, so the taps read it
    // without a per-tap conversion.
    std::array<double,2*inputSize> inputs {};
    std::array<double,2*inputSize> sideInputs {};
    std::array<Controls,inputSize> controls {};
    std::array<Context,inputSize> contexts {};
    std::array<std::array<double,2*outputSize>,2> outputs {};
    int inputWrite {}, outputWrite {}, priming {};
    int sideZeroInputs { inputSize };

    void reset() noexcept { *this = {}; }
    void resetWarm(const Controls& current) noexcept
    {
        // A live quality rebuild preserves physical time. Its empty numerical
        // history is covered by the existing zero-gain fade, not by stopping
        // the analogue clock for another24 input samples.
        *this = {};
        priming=halfDelay;
        controls.fill(current);
    }

    template<class Process>
    [[nodiscard]] Result processWith(float input, const Controls& control,
        const Kernel& kernel, Process&& process) noexcept
    {
        if (kernel.factor == 1) return process(input, control);
        constexpr int im = inputSize-1, om = outputSize-1;
        inputs[static_cast<std::size_t>(inputWrite)] = input;
        inputs[static_cast<std::size_t>(inputWrite+inputSize)] = input;
        const bool sideNonZero = bitCast<std::uint32_t>(control.stereoSide) != 0u;
        if (sideNonZero)
        {
            sideInputs[static_cast<std::size_t>(inputWrite)] = control.stereoSide;
            sideInputs[static_cast<std::size_t>(inputWrite+inputSize)] = control.stereoSide;
            sideZeroInputs = 0;
        }
        else
        {
            if (sideZeroInputs < inputSize)
            {
                sideInputs[static_cast<std::size_t>(inputWrite)] = 0.0;
                sideInputs[static_cast<std::size_t>(inputWrite+inputSize)] = 0.0;
                ++sideZeroInputs;
            }
        }
        const bool sideActive = sideZeroInputs < inputSize;
        controls[static_cast<std::size_t>(inputWrite)] = control;
        const int source = (inputWrite-halfDelay+inputSize)&im;
        // recentInput[-t] is the input t parent samples ago.
        const double* const recentInput = inputs.data()+inputWrite+inputSize;
        const double* const recentSide = sideInputs.data()+inputWrite+inputSize;
        const auto& delayed = controls[static_cast<std::size_t>(source)];
        Context context {};
        // Zero history before the first input is not physical elapsed time.
        // Wait for timestamp0 before advancing the free-running chorus. This
        // keeps a cold A/B's LFO/clock chronology aligned after its FIR delay.
        const bool ready = priming >= halfDelay;
        if (!ready) ++priming;
        std::array<double, VoiceVcaAntialias::maximumFactor> drives {};
        std::array<double, VoiceVcaAntialias::maximumFactor> sideDrives {};
        const auto reconstructRing = [&](const double* recent,
                                         std::array<double, VoiceVcaAntialias::maximumFactor>& out) noexcept {
            out[0] = recent[-halfDelay];
            if (kernel.factor == 4)
            {
                Double2 d12Even = Double2::Splat(0.0);
                Double2 d12Odd = Double2::Splat(0.0);
                double d3Even = 0.0;
                double d3Odd = 0.0;
                for (int tap = 0; tap < VoiceVcaAntialias::delaySamples; tap += 2)
                {
                    const auto t0 = static_cast<std::size_t>(tap);
                    const auto t1 = static_cast<std::size_t>(tap + 1);
                    const Double2 x0 = Double2::Splat(recent[-tap]);
                    const Double2 x1 = Double2::Splat(recent[-(tap + 1)]);
                    d12Even = double2MulAdd(
                        d12Even,
                        double2Pack(kernel.interpolation[1][t0], kernel.interpolation[2][t0]),
                        x0);
                    d12Odd = double2MulAdd(
                        d12Odd,
                        double2Pack(kernel.interpolation[1][t1], kernel.interpolation[2][t1]),
                        x1);
                    d3Even += kernel.interpolation[3][t0] * recent[-tap];
                    d3Odd += kernel.interpolation[3][t1] * recent[-(tap + 1)];
                }
                const Double2 d12 = d12Even + d12Odd;
                out[1] = double2Low(d12);
                out[2] = double2High(d12);
                out[3] = d3Even + d3Odd;
            }
            else
            {
                for (int phase = 1; phase < kernel.factor; ++phase)
                {
                    const auto& interp = kernel.interpolation[static_cast<std::size_t>(phase)];
                    Double2 acc = Double2::Splat(0.0);
                    for (int tap = 0; tap < VoiceVcaAntialias::delaySamples; tap += 2)
                    {
                        const Double2 c = double2Pack(
                            interp[static_cast<std::size_t>(tap)],
                            interp[static_cast<std::size_t>(tap + 1)]);
                        const Double2 x = double2Pack(recent[-tap], recent[-(tap + 1)]);
                        acc = double2MulAdd(acc, c, x);
                    }
                    out[static_cast<std::size_t>(phase)] = double2Low(acc) + double2High(acc);
                }
            }
        };
        if (ready)
        {
            reconstructRing(recentInput, drives);
            if (sideActive)
                reconstructRing(recentSide, sideDrives);
        }
        Controls sideControl {};
        if (sideActive)
            sideControl = delayed;
        for (int phase=0; phase<kernel.factor; ++phase)
        {
            const Controls& activeControl = sideActive
                ? (sideControl.stereoSide = static_cast<float>(sideDrives[static_cast<std::size_t>(phase)]),
                   sideControl)
                : delayed;
            const auto result = ready
                ? process(static_cast<float>(drives[static_cast<std::size_t>(phase)]), activeControl)
                : Result {};
            const auto slot = static_cast<std::size_t>((outputWrite+phase)&om);
            outputs[0][slot] = outputs[0][slot+outputSize] = result.left;
            outputs[1][slot] = outputs[1][slot+outputSize] = result.right;
            // The decimator's centre is its phase-zero output sample.
            if (phase==0) context=result.context;
        }
        contexts[static_cast<std::size_t>(inputWrite)] = context;
        Result result {};
        result.context=contexts[static_cast<std::size_t>(source)];
        const int centre=(kernel.taps-1)/2;
        // recentOutput[c][-t] is channel c's output t local samples ago.
        const double* const recentOutput[2] {
            outputs[0].data()+outputWrite+outputSize,
            outputs[1].data()+outputWrite+outputSize };
#if defined(YOUKNOW_HAS_DOUBLE2_SIMD)
        std::array<Double2, 4> partial {};
        partial[0] = double2Splat(kernel.decimation[static_cast<std::size_t>(centre)])
            * double2Pack(recentOutput[0][-centre], recentOutput[1][-centre]);
        int i = 0;
        for (; i + 4 <= kernel.pairCount; i += 4)
        {
            for (int lane = 0; lane < 4; ++lane)
            {
                const auto& pair = kernel.pairs[static_cast<std::size_t>(i + lane)];
                const Double2 a = double2Pack(recentOutput[0][-pair.tap],
                                              recentOutput[1][-pair.tap]);
                const Double2 b = double2Pack(recentOutput[0][-pair.opposite],
                                              recentOutput[1][-pair.opposite]);
                partial[static_cast<std::size_t>(lane)] = double2MulAdd(
                    partial[static_cast<std::size_t>(lane)],
                    double2Splat(pair.weight), a + b);
            }
        }
        for (; i < kernel.pairCount; ++i)
        {
            const auto& pair=kernel.pairs[static_cast<std::size_t>(i)];
            const Double2 a = double2Pack(recentOutput[0][-pair.tap],
                                          recentOutput[1][-pair.tap]);
            const Double2 b = double2Pack(recentOutput[0][-pair.opposite],
                                          recentOutput[1][-pair.opposite]);
            partial[0] = double2MulAdd(partial[0], double2Splat(pair.weight), a + b);
        }
        const Double2 sum = (partial[0] + partial[1]) + (partial[2] + partial[3]);
        result.left=static_cast<float>(double2Low(sum));
        result.right=static_cast<float>(double2High(sum));
#else
        std::array<double,2> sum {
            kernel.decimation[static_cast<std::size_t>(centre)] * recentOutput[0][-centre],
            kernel.decimation[static_cast<std::size_t>(centre)] * recentOutput[1][-centre] };
        for (int i=0; i<kernel.pairCount; ++i)
        {
            const auto& pair=kernel.pairs[static_cast<std::size_t>(i)];
            for (int channel=0; channel<2; ++channel)
                sum[static_cast<std::size_t>(channel)] += pair.weight
                    * (static_cast<double>(recentOutput[channel][-pair.tap])
                     + static_cast<double>(recentOutput[channel][-pair.opposite]));
        }
        result.left=static_cast<float>(sum[0]);
        result.right=static_cast<float>(sum[1]);
#endif
        inputWrite=(inputWrite+1)&im;
        outputWrite=(outputWrite+kernel.factor)&om;
        return result;
    }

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
