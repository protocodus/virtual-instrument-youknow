#include "../Source/DSP/YouKnowCoupledMixer.h"
#include "../Source/DSP/YouKnowEngine.h"
#include "../Source/DSP/YouKnowProductHardwareRealism.h"
#include "../Source/DSP/YouKnowVcaControl.h"
#include "../Source/DSP/YouKnowWrightOmega.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace
{
using Mixer = youknow::CoupledSubMixer;

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

bool sameBits(double first, double second)
{
    return std::bit_cast<std::uint64_t>(first) == std::bit_cast<std::uint64_t>(second);
}

// Frozen C56 update composed from the independent on-demand public node
// solve. It never reads PreparedCoefficients or the instance process path.
struct ReferenceC56
{
    double capacitorVolts {};
    double capacitorAmps {};

    void prime(const Mixer::Calibration& c, double source, double rail, double gate)
    {
        capacitorVolts = Mixer::solve(c, source, rail, gate, 0.0, 0.0).waveVolts;
        capacitorAmps = 0.0;
    }

    Mixer::Result process(const Mixer::Calibration& c, double source,
                          double rail, double gate, double seconds)
    {
        const double companionOhms = seconds / (2.0 * Mixer::couplingFarads);
        const double history = capacitorVolts + companionOhms * capacitorAmps;
        const auto result = Mixer::solve(c, source, rail, gate,
            1.0 / (c.loadOhms + companionOhms), history);
        capacitorVolts = result.waveVolts - result.filterVolts;
        capacitorAmps = result.capacitorAmps;
        return result;
    }
};

void testPreparedTrajectory()
{
    const auto nominal = Mixer::evidenceCalibration();
    auto alternate = nominal;
    alternate.sourceOhms = 32000.0;
    alternate.loadOhms = 8200.0;
    alternate.diodeSlopeVolts = 0.041;
    alternate.diodeReferenceAmps = 0.000082;
    alternate.diodeDropVolts = 0.71;
    alternate.collectorOnVolts = 0.13;
    auto constantDrop = nominal;
    constantDrop.sourceOhms = 10000.0;
    constantDrop.loadOhms = 47000.0;
    constantDrop.diodeSlopeVolts = 0.0;
    constantDrop.diodeReferenceAmps = 0.0;
    constantDrop.collectorOnVolts = 0.1;
    const std::array calibrations { nominal, alternate, constantDrop };
    constexpr std::array rates { 8000.0, 44100.0, 48000.0, 96000.0, 192000.0 };
    constexpr std::array gates { -0.2, 0.0, 1.0e-12, 0.3,
        1.0 - 1.0e-12, 1.0, 1.2 };

    Mixer mixer;
    ReferenceC56 reference;
    mixer.prime(nominal, 0.4, 5.0, 0.5);
    reference.prime(nominal, 0.4, 5.0, 0.5);
    int checked = 0;
    for (const auto& calibration : calibrations)
    {
        require(calibration.valid(), "prepared trajectory calibration invalid");
        for (const double rate : rates)
            for (const bool promotedFloatInterval : { false, true })
            {
                // Engine C56 uses its float reciprocal promoted to double;
                // direct scientific fixtures also use an exact double step.
                const double seconds = promotedFloatInterval
                    ? static_cast<double>(static_cast<float>(1.0 / rate))
                    : 1.0 / rate;
                const auto coefficients = Mixer::prepareCoefficients(calibration, seconds);
                const double chargeBefore = mixer.capacitorVolts();
                require(sameBits(chargeBefore, reference.capacitorVolts),
                        "coefficient rebuild replaced retained C56 charge");
                for (int sample = 0; sample < 64; ++sample)
                {
                    const double source = 0.12 + 2.3 * std::sin(checked * 0.17);
                    const double rail = Mixer::railFullScaleVolts
                        * (0.5 + 0.49 * std::sin(checked * 0.013));
                    const double gate = gates[static_cast<std::size_t>(sample) % gates.size()];
                    const auto expected = reference.process(calibration, source, rail, gate, seconds);
                    const auto actual = mixer.process(calibration, coefficients, source, rail, gate);
                    require(sameBits(actual.waveVolts, expected.waveVolts)
                        && sameBits(actual.filterVolts, expected.filterVolts)
                        && sameBits(actual.capacitorAmps, expected.capacitorAmps)
                        && sameBits(actual.subOffAmps, expected.subOffAmps)
                        && sameBits(actual.subOnAmps, expected.subOnAmps),
                        "prepared mixer changed the public node solve");
                    require(sameBits(mixer.capacitorVolts(), reference.capacitorVolts),
                            "prepared mixer changed the retained C56 trajectory");
                    ++checked;
                }
            }
    }
    std::cout << "prepared/on-demand C56 trajectories: " << checked
              << " samples bit-identical across circuits, rates and gate boundaries\n";
}

// Independent log-current bisection, followed by node-voltage bisection.
// It does not reuse the production Newton solve or its initial estimate.
long double diodeCurrent(const Mixer::Calibration& c, long double voltage,
                         long double resistance)
{
    long double low = -120.0L, high = 5.0L;
    for (int iteration = 0; iteration < 100; ++iteration)
    {
        const long double logarithm = (low + high) * 0.5L;
        const long double residual = resistance * std::exp(logarithm)
            + c.diodeDropVolts + c.diodeSlopeVolts
                * (logarithm - std::log(static_cast<long double>(c.diodeReferenceAmps)))
            - voltage;
        if (residual > 0.0L)
            high = logarithm;
        else
            low = logarithm;
    }
    return std::exp((low + high) * 0.5L);
}

long double referenceWave(const Mixer::Calibration& c, double source,
    double rail, double gate, double loadG, double history)
{
    const long double sourceG = 1.0L / c.sourceOhms;
    const long double baseG = sourceG + loadG;
    const long double base = (sourceG * source + loadG * history) / baseG;
    long double low = base;
    long double high = std::max({ base, static_cast<long double>(rail),
        static_cast<long double>(c.collectorOnVolts) }) + 1.0L;
    for (int iteration = 0; iteration < 100; ++iteration)
    {
        const long double wave = (low + high) * 0.5L;
        const long double current = gate * diodeCurrent(c, rail - wave, 60000.0L)
            + (1.0L - gate) * diodeCurrent(c, c.collectorOnVolts - wave, 27000.0L);
        const long double residual = baseG * (wave - base) - current;
        if (residual > 0.0L)
            high = wave;
        else
            low = wave;
    }
    return (low + high) * 0.5L;
}

double settledSubFundamentalEquivalentSwing(const Mixer::Calibration& c, double control)
{
    Mixer mixer;
    const double source = c.sourceBiasVolts + c.sourceScale
        * c.oscillatorDriveScale * 6.0 * c.pulseSourceScale;
    const double rail = Mixer::railFullScaleVolts * control;
    mixer.prime(c, source, rail, 0.5);
    constexpr int rate = 48000;
    constexpr int samplesPerHalf = 240; // 100 Hz isolated SUB
    double real = 0.0, imaginary = 0.0;
    for (int sample = 0; sample < rate; ++sample)
    {
        const double gate = (sample / samplesPerHalf) % 2;
        const auto value = mixer.process(c, source, rail, gate, 1.0 / rate);
        if (sample >= rate - 4800)
        {
            const double phase = 2.0 * std::acos(-1.0) * 100.0 * sample / rate;
            real += value.filterVolts * std::cos(phase);
            imaginary += value.filterVolts * std::sin(phase);
        }
    }
    // The original calibration analyzer uses the isolated fundamental. A
    // square's peak-to-peak equivalent is pi times its complex coefficient;
    // unlike raw extrema this is not raised by C56's within-cycle droop.
    return std::acos(-1.0) * std::hypot(real, imaginary) / 4800.0;
}

// Hides a constant from the optimiser. Clang folds a constant a*b + c with
// one rounding even where the target then computes it with two, so a solve
// of constants could differ from the same solve at run time.
double opaque(double value)
{
    volatile double hidden = value;
    return hidden;
}

// Records below were taken at run time on x86-64 (GCC 13, SSE2 doubles,
// nothing contracted). A target that fuses a*b + c (AArch64) moves the
// junction argument by an ulp, up to 1.1e-13 of e^v at |v| <= 708, as the
// frozen tables' last bits show; there a record holds to 2^-40.
bool matchesRecord(double actual, double recorded)
{
#if defined(__x86_64__) || defined(_M_X64)
    return sameBits(actual, recorded);
#else
    return std::abs(actual - recorded) <= 0x1p-40 * std::abs(recorded);
#endif
}

// y + ln y = v by the Newton iteration used by ProtocodusDSP::math::WrightOmega
// (overflow-safe factor = y > 1 ? 1 / (1 + 1 / y) : y / (y + 1)) without the
// underflow / non-finite guards, so testWrightOmegaUnderflow verifies those
// guards leave every finite point bit-identical.
double unguardedWrightOmega(double v)
{
    using namespace protocodus::dsp::math;
    double y = v > 1.0 ? v - Log(v) : Exp(v);
    for (int iteration = 0; iteration < 12; ++iteration)
    {
        const double factor = y > 1.0 ? 1.0 / (1.0 + 1.0 / y) : y / (y + 1.0);
        const double delta = (y + Log(y) - v) * factor;
        y -= delta;
        if (Abs(delta) <= 1.0e-15 * y)
            break;
    }
    return y;
}

// The Wright omega solve (wrightOmega, shared by the SUB law, both VCA
// control tables and the resonance and noise junctions) and the SUB diode's
// own per-sample solve. e^v underflows to 0 below v = -708.39; there the
// root is 0 to double precision and must not become NaN. Wherever the
// unguarded solve was finite, the result keeps its value.
void testWrightOmegaUnderflow()
{
    using youknow::wrightOmega;
    using Law = youknow::SubLevelDiodeLaw;
    constexpr double infinity = std::numeric_limits<double>::infinity();

    constexpr std::array<std::array<double, 2>, 13> omega { {
        { -0x1.6231eb851eb84p+9, 0x1.01a5ff6ed4b6fp-1022 },
        { -0x1.62p+9, 0x1.7c8ab2288c9abp-1022 },
        { -0x1.5ep+9, 0x1.14f2b0fb9307fp-1010 },
        { -0x1.9p+6, 0x1.a8c1f14e2af5dp-145 },
        { -0x1.0cp+5, 0x1.973c0b00b76cbp-49 },
        { -0x1.6cccccccccccdp+2, 0x1.b51a2fc1a5cf1p-9 },
        { -0x1p+0, 0x1.1d25cf210482ep-2 },
        { 0x0p+0, 0x1.22609af8e9657p-1 },
        { 0x1p+0, 0x1p+0 },
        { 0x1.8p+0, 0x1.43d46674b2433p+0 },
        { 0x1.9p+5, 0x1.71577d25559b8p+5 },
        { 0x1.7fp+8, 0x1.79114ca227261p+8 },
        { 0x1.e848p+19, 0x1.e84645e773603p+19 } } };
    for (const auto& [v, y] : omega)
        require(matchesRecord(wrightOmega(opaque(v)), y), "Wright omega moved for an ordinary argument");
    const auto prepared = Law::prepareForwardCurrent(60000.0, 0.026, 8.0e-5, 0.6);
    constexpr std::array<std::array<double, 2>, 10> forward { {
        { -0x1.1p+4, 0x1.bcbb7827dc521p-991 },
        { -0x1.4p+2, 0x1.9364aa1304655p-325 },
        { -0x1p+0, 0x1.867c5cc280559p-103 },
        { 0x0p+0, 0x1.11e1213f57ccp-47 },
        { 0x1.3333333333333p-2, 0x1.abf24e3ecfcb3p-31 },
        { 0x1.3333333333333p-1, 0x1.c1b4bb9dfd2c6p-20 },
        { 0x1p+0, 0x1.01c41f981aa96p-17 },
        { 0x1.4p+2, 0x1.33bd508f603abp-14 },
        { 0x1.3d70a3d70a3d7p+3, 0x1.4528020a82052p-13 },
        { 0x1.ep+4, 0x1.007d5ec1af031p-11 } } };
    for (const auto& [volts, amps] : forward)
        require(matchesRecord(Law::forwardCurrent(opaque(volts), prepared), amps),
                "SUB diode current moved for an ordinary voltage");
    constexpr std::array<std::array<double, 2>, 4> gain { {
        { 0x1.0624dd2f1a9fcp-10, 0x1.8b838e40f0c6cp-57 },
        { 0x1.999999999999ap-4, 0x1.3f746274bbd8cp-7 },
        { 0x1p-1, 0x1.c7621b6c7c4dp-2 },
        { 0x1.ff7ced916872bp-1, 0x1.ff6e3d508bdf7p-1 } } };
    for (const auto& [control, value] : gain)
        require(matchesRecord(Law::exactGain(opaque(control)), value), "SUB law moved for an ordinary control");
    using Resonance = youknow::YouKnowEngine::CircuitDerivedResonanceProfile;
    using Noise = youknow::YouKnowEngine::CircuitDerivedNoiseLevelProfile;
    require(matchesRecord(Resonance::junctionCollectorCurrent(opaque(0x1p+0)), 0x1.87b395a7a711fp-17)
                && matchesRecord(Noise::junctionCollectorCurrent(opaque(0x1p+0)), 0x1.46f4f67889d8ap-15),
            "junction collector current moved for an ordinary hold");
    const youknow::VcaControlCircuit circuit(0.026, 10.0, 0.0015);
    require(matchesRecord(circuit.capacitorCoordinate(opaque(0x1.0624dd2f1a9fcp-10)), 0x1.372712ff32e29p-11),
            "VCA control circuit moved for an ordinary control");

    // Below the underflow: exactly +0, and the same limit at every call site.
    for (const double v : { -708.39, -708.4, -740.0, -745.2, -1.0e4, -1.0e300, -infinity })
        require(sameBits(wrightOmega(v), 0.0), "Wright omega below e^v's underflow is not +0");
    for (const double volts : { -18.0, -18.5, -30.0, -1.0e6 })
        require(sameBits(Law::forwardCurrent(volts, prepared), 0.0),
                "deeply reverse-biased SUB diode current is not +0");
    const youknow::VcaControlCircuit cutOff(0.001, 100.0, 1.0);
    require(cutOff.capacitorCoordinate(0.0) == 0.0 && cutOff.capacitorCoordinate(0.5) == 0.5,
            "VCA control circuit far below its knee is not the bare RC coordinate");
    for (const auto current : { &Resonance::junctionCollectorCurrent, &Noise::junctionCollectorCurrent })
    {
        const double reverse = current(-30.0);
        require(std::isfinite(reverse) && reverse < 0.0 && reverse > -1.0e-12
                    && sameBits(reverse, current(-1000.0)) && reverse <= current(0.0),
                "reverse-biased junction does not settle on its saturation current");
    }

    // The same bits as the unguarded solve wherever it was finite.
    for (int step = -708 * 4096; step <= 50 * 4096; ++step)
    {
        const double v = step / 4096.0 + 0x1p-20;
        const double before = unguardedWrightOmega(v);
        require(!std::isfinite(before) || sameBits(wrightOmega(v), before),
                "Wright omega moved where the unguarded solve was finite");
    }

    // Monotone and finite across the underflow.
    double previous = -1.0;
    for (int step = 0; step <= 4096; ++step)
    {
        const double y = wrightOmega(-710.0 + step / 1024.0);
        require(std::isfinite(y) && y >= previous, "Wright omega not monotone across underflow");
        previous = y;
    }
    previous = -1.0;
    for (int step = 0; step <= 4000; ++step)
    {
        const double amps = Law::forwardCurrent(-20.0 + step * 1.0e-3, prepared);
        require(std::isfinite(amps) && amps >= previous,
                "SUB diode current not monotone across underflow");
        previous = amps;
    }
}

// Protocol (OQ-15 in-repo measurement):
// - Engine: YouKnowEngine under ProductHardwareRealismProfile, switching only
//   CoupledSubMixer::SourcePrior between LowerRoot (~4.98 kOhm, 1.5.0 default)
//   and UpperRoot (~95.66 kOhm, 1.4.9 prior), keeping all other profile
//   selections identical.
// - Render: 48 kHz, 256-sample blocks, C4 (MIDI 60), cutoff = 1.0, res = 0.0,
//   envDepth = 0.0, keyFollow = 0.0, VcaMode::Gate, ChorusMode::Off,
//   1.0 s settle followed by 2.0 s (96,000 samples) Hann-windowed analysis.
// - Isolated 50% pulse: saw=off, pulse=on, pwmSource=Manual, pwmDepth=0.0,
//   subLevel=0.0, noiseLevel=0.0. Measures f0/2 sub-harmonic bleed relative to
//   f0 (dBc) via peak Hann-windowed DFT projection near f0 and f0/2.
// - Saw + Sub 100%: compares Sub (f0/2) level with Saw+Sub100% against Sub-only
//   (dB shift) to quantify WAVE-node D6 loading / low-end sub sag.
void testCoupledMixerPulseBleedAndSawSubBalance()
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 256;
    constexpr int settleSamples = 48000;
    constexpr int windowSamples = 96000;
    constexpr double twoPi = 6.28318530717958647692;

    auto renderC4 = [&](Mixer::SourcePrior prior, bool originalTiming,
                        bool saw, bool pulse, float subLevel,
                        youknow::HighPassMode hpf, float calibration) {
        auto engine = std::make_unique<youknow::YouKnowEngine>();
        if (prior == Mixer::SourcePrior::LowerRoot)
        {
            youknow::ProductHardwareRealismProfile::configureBeforePrepare(*engine);
        }
        else
        {
            const auto upperMixer = Mixer::evidenceCalibration(Mixer::SourcePrior::UpperRoot);
            require(youknow::ProductFidelityProfile::tryConfigureBeforePrepare(*engine, &upperMixer)
                        && engine->configureChorusBbdTransferProfile(
                            youknow::ChorusBbdTransferProfile::ServicedBiasAsymmetric)
                        && engine->configureChorusBbdInsertionGainProfile(
                            youknow::ChorusBbdInsertionGainProfile::HoltersParkerJuno60Estimate),
                    "failed to configure UpperRoot comparison engine");
        }
        engine->setOriginalPerformanceMode(originalTiming);
        engine->prepare(sampleRate, blockSize, 1);

        youknow::EngineParameters p;
        youknow::ProductHardwareRealismProfile::applyTo(p);
        p.calibration = calibration;
        p.cutoff = 1.0f;
        p.resonance = 0.0f;
        p.envDepth = 0.0f;
        p.keyFollow = 0.0f;
        p.vcaMode = youknow::VcaMode::Gate;
        p.chorus = youknow::ChorusMode::Off;
        p.highPass = hpf;
        p.sawEnabled = saw;
        p.pulseEnabled = pulse;
        p.pwmSource = youknow::PwmSource::Manual;
        p.pwmDepth = 0.0f;
        p.subLevel = subLevel;
        p.noiseLevel = 0.0f;
        p.attack = 0.0f;
        p.sustain = 1.0f;
        p.release = 0.0f;
        engine->setParameters(p);
        engine->noteOn(60, 1.0f);

        std::vector<float> dummyL(blockSize), dummyR(blockSize);
        for (int off = 0; off < settleSamples; off += blockSize)
            engine->process(dummyL.data(), dummyR.data(),
                            std::min(blockSize, settleSamples - off));

        std::vector<double> out(windowSamples);
        for (int off = 0; off < windowSamples; off += blockSize)
        {
            const int n = std::min(blockSize, windowSamples - off);
            engine->process(dummyL.data(), dummyR.data(), n);
            for (int i = 0; i < n; ++i)
                out[static_cast<std::size_t>(off + i)] = dummyL[static_cast<std::size_t>(i)];
        }
        return out;
    };

    auto hannToneAmplitude = [&](const std::vector<double>& samples, double centerHz,
                                 double spanHz, double stepHz, double* peakHz = nullptr) {
        double bestMag = 0.0;
        double bestFreq = centerHz;
        double windowSum = 0.0;
        std::vector<double> windowed(samples.size());
        for (std::size_t n = 0; n < samples.size(); ++n)
        {
            const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n)
                                                   / static_cast<double>(samples.size())));
            windowed[n] = samples[n] * w;
            windowSum += w;
        }
        for (double f = centerHz - spanHz; f <= centerHz + spanHz + 1e-9; f += stepHz)
        {
            const std::complex<double> rot = std::polar(1.0, -twoPi * f / sampleRate);
            std::complex<double> phase { 1.0, 0.0 };
            std::complex<double> acc {};
            for (double s : windowed)
            {
                acc += s * phase;
                phase *= rot;
            }
            const double mag = std::abs(acc) * 2.0 / windowSum;
            if (mag > bestMag)
            {
                bestMag = mag;
                bestFreq = f;
            }
        }
        if (peakHz != nullptr)
            *peakHz = bestFreq;
        return bestMag;
    };

    auto measurePulseBleedDbc = [&](Mixer::SourcePrior prior, bool originalTiming,
                                    youknow::HighPassMode hpf, float calibration) {
        const auto signal = renderC4(prior, originalTiming, false, true, 0.0f, hpf, calibration);
        double f0Hz = 261.6256;
        const double f0Amp = hannToneAmplitude(signal, 261.6256, 1.5, 0.05, &f0Hz);
        const double halfAmp = hannToneAmplitude(signal, 0.5 * f0Hz, 0.5, 0.05);
        return 20.0 * std::log10(std::max(halfAmp, 1e-15) / std::max(f0Amp, 1e-15));
    };

    const double lowerDirectDbc = measurePulseBleedDbc(
        Mixer::SourcePrior::LowerRoot, false, youknow::HighPassMode::One, 1.0f);
    const double lowerOriginalDbc = measurePulseBleedDbc(
        Mixer::SourcePrior::LowerRoot, true, youknow::HighPassMode::One, 1.0f);
    const double lowerBoostDbc = measurePulseBleedDbc(
        Mixer::SourcePrior::LowerRoot, false, youknow::HighPassMode::Boost, 1.0f);
    const double lowerCal0Dbc = measurePulseBleedDbc(
        Mixer::SourcePrior::LowerRoot, false, youknow::HighPassMode::One, 0.0f);
    const double upperDirectDbc = measurePulseBleedDbc(
        Mixer::SourcePrior::UpperRoot, false, youknow::HighPassMode::One, 1.0f);
    const double upperOriginalDbc = measurePulseBleedDbc(
        Mixer::SourcePrior::UpperRoot, true, youknow::HighPassMode::One, 1.0f);

    require(lowerDirectDbc < -95.0 && lowerOriginalDbc < -95.0
                && lowerBoostDbc < -95.0 && lowerCal0Dbc < -95.0,
            "LowerRoot isolated 50% pulse f0/2 bleed exceeded -95 dBc");
    require(upperDirectDbc > -20.0 && upperOriginalDbc > -20.0,
            "UpperRoot isolated 50% pulse f0/2 bleed was unexpectedly small");

    auto measureSawSubShiftDb = [&](Mixer::SourcePrior prior) {
        const auto subOnly = renderC4(prior, false, false, false, 1.0f,
                                      youknow::HighPassMode::One, 1.0f);
        const auto sawSub = renderC4(prior, false, true, false, 1.0f,
                                     youknow::HighPassMode::One, 1.0f);
        double subHz = 130.8128;
        const double subOnlyAmp = hannToneAmplitude(subOnly, 130.8128, 1.0, 0.05, &subHz);
        const double sawSubAmp = hannToneAmplitude(sawSub, subHz, 0.25, 0.05);
        return 20.0 * std::log10(std::max(sawSubAmp, 1e-15) / std::max(subOnlyAmp, 1e-15));
    };
    const double lowerSawSubShiftDb = measureSawSubShiftDb(Mixer::SourcePrior::LowerRoot);
    const double upperSawSubShiftDb = measureSawSubShiftDb(Mixer::SourcePrior::UpperRoot);
    require(std::abs(lowerSawSubShiftDb) < 1.0 && upperSawSubShiftDb < -2.0,
            "Saw+Sub100% WAVE loading contrast between LowerRoot and UpperRoot moved out of range");

    const auto savedFlags = std::cout.flags();
    const auto savedPrecision = std::cout.precision();
    std::cout << std::fixed << std::setprecision(2)
              << "OQ-15 C4 48kHz isolated 50% pulse f0/2 bleed: "
              << "LowerRoot(Direct=" << lowerDirectDbc
              << " dBc, Original=" << lowerOriginalDbc
              << " dBc, Boost=" << lowerBoostDbc
              << " dBc, cal0=" << lowerCal0Dbc
              << " dBc) vs UpperRoot(Direct=" << upperDirectDbc
              << " dBc, Original=" << upperOriginalDbc
              << " dBc); Saw+Sub100% f0/2 shift vs Sub-only: LowerRoot="
              << lowerSawSubShiftDb << " dB, UpperRoot="
              << upperSawSubShiftDb << " dB\n";
    std::cout.flags(savedFlags);
    std::cout.precision(savedPrecision);
}
}

int main()
{
    try
    {
        auto c = Mixer::evidenceCalibration();
        const auto upper = Mixer::evidenceCalibration(Mixer::SourcePrior::UpperRoot);
        require(c.valid() && upper.valid(), "evidence calibration invalid");
        // OQ-15: default evidence calibration selects balanced LowerRoot (~4.98k),
        // while UpperRoot (~95.66k) remains explicitly available.
        require(c.sourceOhms > 4900.0 && c.sourceOhms < 5000.0,
                "default evidence calibration no longer selects lower source root");
        require(upper.sourceOhms > 95000.0 && upper.sourceOhms < 96000.0,
                "upper-root evidence calibration moved");
        auto invalid = c;
        invalid.diodeReferenceAmps = 0.0;
        require(!invalid.valid(), "soft diode accepted missing current reference");
        for (const auto& root : { c, upper })
        {
            require(std::abs(root.pinToCoreGain - 68000.0 / 4700.0) < 1.0e-14,
                    "physical hybrid input coordinate changed");
            const double effective = root.sourceOhms * root.loadOhms
                / (root.sourceOhms + root.loadOhms);
            require(std::abs(effective * root.diodeReferenceAmps * root.pinToCoreGain
                - 2.0 * 7.57 * 0.738 * 0.4) < 1.0e-12,
                "SUB endpoint prior not preserved");
            require(std::abs(root.sourceScale * root.pinToCoreGain
                * root.loadOhms / (root.sourceOhms + root.loadOhms) - 0.4) < 1.0e-14,
                "independent source-coordinate mapping changed");
        }

        double worstVolts = 0.0, worstAmps = 0.0;
        int cases = 0;
        for (const double source : { -3.0, -0.1, 0.425, 3.0 })
            for (const double rail : { 0.0, 1.0, Mixer::railFullScaleVolts })
                for (const double gate : { 0.0, 0.3, 1.0 })
                    for (const double loadG : { 0.0, 1.0 / c.loadOhms })
                        for (const double history : { -1.0, 2.0 })
                        {
                            const auto result = Mixer::solve(c, source, rail, gate, loadG, history);
                            const auto expected = referenceWave(c, source, rail, gate, loadG, history);
                            worstVolts = std::max(worstVolts,
                                std::abs(result.waveVolts - static_cast<double>(expected)));
                            const double residual = (source - result.waveVolts) / c.sourceOhms
                                + (history - result.waveVolts) * loadG
                                + result.subOffAmps + result.subOnAmps;
                            worstAmps = std::max(worstAmps, std::abs(residual));
                            ++cases;
                        }
        require(worstVolts < 2.0e-12, "soft coupled mixer disagrees with independent KCL oracle");
        require(worstAmps < 1.0e-14, "soft coupled mixer loses junction current");

        // Adding SUB changes the same node's incremental source gain. A sum
        // of independent waveform rails cannot satisfy both operating points.
        const double g = 1.0 / c.loadOhms;
        const auto dryLow = Mixer::solve(c, 0.4, 0.0, 1.0, g, 0.4);
        const auto dryHigh = Mixer::solve(c, 0.6, 0.0, 1.0, g, 0.4);
        const auto subLow = Mixer::solve(c, 0.4, Mixer::railFullScaleVolts, 1.0, g, 0.4);
        const auto subHigh = Mixer::solve(c, 0.6, Mixer::railFullScaleVolts, 1.0, g, 0.4);
        require((subHigh.waveVolts - subLow.waveVolts)
            < 0.98 * (dryHigh.waveVolts - dryLow.waveVolts),
            "conducting SUB diode failed to load moving WAVE source");

        double worstExtremeRelativeKcl = 0.0;
        for (const double sourceR : { 1.0, 1.0e9 })
            for (const double loadR : { 1.0, 1.0e9 })
                for (const double slope : { 1.0e-4, 0.2 })
                    for (const double reference : { 1.0e-30, 0.1 })
                        for (const double source : { -2000.0, 2000.0 })
                            for (const double rail : { -30.0, 30.0 })
                                for (const double gate : { 0.0, 0.5, 1.0 })
                                {
                                    auto extreme = c;
                                    extreme.sourceOhms = sourceR;
                                    extreme.loadOhms = loadR;
                                    extreme.diodeSlopeVolts = slope;
                                    extreme.diodeReferenceAmps = reference;
                                    require(extreme.valid(), "extreme numerical fixture invalid");
                                    const auto value = Mixer::solve(extreme, source, rail, gate,
                                                                  1.0 / loadR, -1000.0);
                                    require(std::isfinite(value.waveVolts)
                                        && std::isfinite(value.filterVolts)
                                        && std::isfinite(value.subOffAmps)
                                        && std::isfinite(value.subOnAmps),
                                        "validated mixer domain produced non-finite state");
                                    const double sourceCurrent = (source - value.waveVolts) / sourceR;
                                    const double loadCurrent = (-1000.0 - value.waveVolts) / loadR;
                                    const double residual = sourceCurrent + loadCurrent
                                        + value.subOffAmps + value.subOnAmps;
                                    const double scale = std::max(1.0e-12, std::abs(sourceCurrent)
                                        + std::abs(loadCurrent) + value.subOffAmps + value.subOnAmps);
                                    worstExtremeRelativeKcl = std::max(worstExtremeRelativeKcl,
                                                                     std::abs(residual) / scale);
                                }
        std::cout << "extreme relative KCL=" << worstExtremeRelativeKcl << '\n';
        require(worstExtremeRelativeKcl < 1.0e-6,
                "bounded mixer Newton solve lost current at validated numerical limits");

        const double full = settledSubFundamentalEquivalentSwing(c, 1.0);
        double worstLawDb = 0.0;
        for (const int byte : { 25, 38, 51, 64, 76, 89, 102, 114 })
        {
            const double control = byte / 127.0;
            const double actual = settledSubFundamentalEquivalentSwing(c, control) / full;
            const double expected = youknow::SubLevelDiodeLaw::exactGain(control);
            worstLawDb = std::max(worstLawDb, std::abs(20.0 * std::log10(actual / expected)));
        }
        // The capture fixes a settled aggregate. Finite C56 ripple creates a
        // small pitch-dependent departure; do not force its endpoint by gain.
        require(worstLawDb < 0.1, "coupled diode discarded calibrated isolated SUB law");
        std::cout << "C56 endpoint error dB=" << 20.0 * std::log10(full * c.pinToCoreGain
            / (2.0 * 7.57 * 0.738 * 0.4)) << " SUB law error dB=" << worstLawDb << '\n';
        require(std::abs(20.0 * std::log10(full * c.pinToCoreGain
            / (2.0 * 7.57 * 0.738 * 0.4))) < 0.15,
            "finite C56 circuit lost nominal SUB balance");

        Mixer mixer;
        mixer.prime(c, 0.4, 5.0, 0.5);
        for (int i = 0; i < 1000; ++i)
            static_cast<void>(mixer.process(c, 0.4 + 0.2 * std::sin(i * 0.12), 5.0,
                          (i / 20) % 2, 1.0 / 48000.0));
        const double chargeBefore = mixer.capacitorVolts();
        require(std::isfinite(chargeBefore), "coupled capacitor state not finite");
        const auto changedRate = mixer.process(c, 0.4, 5.0, 0.0, 1.0 / 192000.0);
        require(std::isfinite(changedRate.filterVolts)
            && std::abs(mixer.capacitorVolts() - chargeBefore) < 0.01,
            "rate change replaced retained C56 voltage");
        testPreparedTrajectory();
        testWrightOmegaUnderflow();
        testCoupledMixerPulseBleedAndSawSubBalance();
        std::cout << "soft coupled mixer: cases=" << cases
                  << " worst_node_error_V=" << worstVolts
                  << " worst_KCL_A=" << worstAmps
                  << " extreme_relative_KCL=" << worstExtremeRelativeKcl
                  << " isolated_SUB_law_error_dB=" << worstLawDb << '\n';
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
