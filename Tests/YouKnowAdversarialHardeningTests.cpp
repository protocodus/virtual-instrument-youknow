#include "DSP/YouKnowChorus.h"
#include "DSP/YouKnowCommonVcaControlNoise.h"
#include "DSP/YouKnowCoupledMixer.h"
#include "DSP/YouKnowEngine.h"
#include "DSP/YouKnowEvidenceVca.h"
#include "DSP/YouKnowHeadphoneOutput.h"
#include "DSP/YouKnowHighPassSwitch.h"
#include "DSP/YouKnowNoiseC41.h"
#include "DSP/YouKnowOutputNetwork.h"
#include "DSP/YouKnowSubLevel.h"
#include "DSP/YouKnowVcaControl.h"
#include "DSP/YouKnowWrightOmega.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace youknow
{
struct YouKnowTestAccess
{
    static float chorusOnePoleG(float cutoffHz, float sampleRate) noexcept
    {
        return Chorus::onePoleG(cutoffHz, sampleRate);
    }

    static Chorus::BiquadCoefficients chorusSallenKey(float cutoffHz, float q,
                                                      float sampleRate) noexcept
    {
        return Chorus::sallenKeyCoefficients(cutoffHz, q, sampleRate);
    }

    static double zonedHermiteTanhUnchecked(double value) noexcept
    {
        return YouKnowEngine::OtaCascade::zonedHermiteTanhUnchecked(value);
    }
};
} // namespace youknow

namespace
{
using namespace youknow;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr float kNaNf = std::numeric_limits<float>::quiet_NaN();
constexpr float kInff = std::numeric_limits<float>::infinity();

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void testStructBudget()
{
    static_assert(alignof(long double) != 8 || sizeof(YouKnowEngine) <= 673904,
                  "YouKnowEngine grew beyond 8-byte-aligned baseline budget");
    static_assert(alignof(long double) != 8 || alignof(YouKnowEngine) == 8,
                  "YouKnowEngine alignment must remain 8 bytes for Rack heap");
    static_assert(sizeof(YouKnowEngine) <= 675840,
                  "YouKnowEngine grew beyond 660 KiB Rack budget");
    static_assert(alignof(YouKnowEngine) <= alignof(long double),
                  "YouKnowEngine alignment must not exceed long double alignment");
    // Raised +72 B (238168 -> 238240) for ProtocodusDSP TptSvfSection<float>
    // precomputed m0/m1/m2 mix gains replacing scalar biquad coefficients.
    static_assert(sizeof(Chorus) <= 238240 && alignof(Chorus) == 8,
                  "Chorus size or alignment exceeded Rack heap budget");
}

void testWrightOmegaAdversarial()
{
    require(std::isnan(wrightOmega(kNaN)), "wrightOmega(NaN) should remain NaN");
    require(std::isinf(wrightOmega(kInf)) && wrightOmega(kInf) > 0.0,
            "wrightOmega(+Inf) should be +Inf");
    require(wrightOmega(-kInf) == 0.0, "wrightOmega(-Inf) should be 0");
    const double huge = wrightOmega(std::numeric_limits<double>::max());
    require(std::isfinite(huge) && huge > 0.0,
            "wrightOmega(DBL_MAX) must stay finite without overflow");
    require(wrightOmega(-std::numeric_limits<double>::max()) == 0.0,
            "wrightOmega(-DBL_MAX) must underflow cleanly to 0");
}

void testVcaControlAdversarial()
{
    const VcaControlCircuit circuit(0.026, 10.0, 0.0015);
    for (double bad : { kNaN, kInf, -kInf, -1.0e100, 1.0e100 })
    {
        const double q = circuit.capacitorCoordinate(bad);
        require(std::isfinite(q), "VcaControl capacitorCoordinate non-finite");

        const double a = circuit.advance(bad, 0.5, 1.0 / 48000.0);
        require(std::isfinite(a) && a >= 0.0 && a <= 1.0,
                "VcaControl advance(bad control) failed");

        const double b = circuit.advance(0.25, bad, 1.0 / 48000.0);
        require(std::isfinite(b) && b >= 0.0 && b <= 1.0,
                "VcaControl advance(bad target) failed");

        const double c = circuit.advance(0.25, 0.75, bad);
        require(std::isfinite(c) && c >= 0.0 && c <= 1.0,
                "VcaControl advance(bad seconds) failed");

        const double d = circuit.advanceDriven(
            bad, 1.0 / 48000.0, [bad](double) noexcept { return bad; }, 4);
        require(std::isfinite(d) && d >= 0.0 && d <= 1.0,
                "VcaControl advanceDriven(bad) failed");
    }
    const double zeroSteps = circuit.advanceDriven(
        0.3, 1.0 / 48000.0, [](double) noexcept { return 0.8; }, 0);
    require(std::isfinite(zeroSteps) && zeroSteps == 0.3,
            "VcaControl advanceDriven(0 steps) failed");
}

void testHighPassSwitchAdversarial()
{
    HighPassSwitchCircuit hpf;
    const auto clip = [](double x) noexcept {
        return protocodus::dsp::math::Clamp(x, -13.5, 13.5);
    };

    // Hostile prepare() parameters including 10/(rate*fastTau) > INT_MAX.
    for (const auto& [rate, ron] : std::array<std::pair<double, double>, 7> {{
             { 0.0, 80.0 },
             { -48000.0, 80.0 },
             { kNaN, 80.0 },
             { 48000.0, 0.0 },
             { 48000.0, -10.0 },
             { 48000.0, kNaN },
             { 48000.0, 1.0e-12 },
         }})
    {
        hpf.prepare(rate, ron);
        const double out = hpf.process(0.5, 0, clip);
        require(std::isfinite(out), "HighPassSwitch produced non-finite after hostile prepare");
    }

    hpf.prepare(48000.0, 110.0);
    hpf.setBoostResistors(0.0, kNaN, -1.0);
    for (double bad : { kNaN, kInf, -kInf })
    {
        const double out = hpf.process(bad, 0, clip);
        require(std::isfinite(out), "HighPassSwitch did not sanitize non-finite input");
    }
    // Verify clean recovery after non-finite inputs against a clean reference.
    HighPassSwitchCircuit cleanHpf;
    cleanHpf.prepare(48000.0, 110.0);
    double peak = 0.0;
    double lateMaxErr = 0.0;
    for (int i = 0; i < 256; ++i)
    {
        const double x = 0.25 * std::sin(0.1 * i);
        const double out = hpf.process(x, 0, clip);
        const double ref = cleanHpf.process(x, 0, clip);
        require(std::isfinite(out), "HighPassSwitch did not recover to finite audio");
        if (i >= 192)
        {
            peak = std::max(peak, std::abs(out));
            lateMaxErr = std::max(lateMaxErr, std::abs(out - ref));
        }
    }
    require(peak > 0.05 && lateMaxErr < 1.0e-12,
            "HighPassSwitch did not recover to clean non-trivial signal");

    // Also verify finite huge-voltage spike stays finite without latching NaN.
    const double spikeOut = hpf.process(1.0e20, 0, clip);
    require(std::isfinite(spikeOut), "HighPassSwitch produced non-finite on huge spike");
    for (int i = 0; i < 64; ++i)
    {
        const double out = hpf.process(0.25 * std::sin(0.1 * i), 0, clip);
        require(std::isfinite(out), "HighPassSwitch latched non-finite after huge spike");
    }
}

void testChorusAdversarial()
{
    // Pre-prepare lifecycle safety (no nullptr dereference, no NaN).
    {
        auto chorus = std::make_unique<Chorus>();
        const double moment = chorus->bucketNoiseCosineMoment(40000.0);
        require(moment == 0.0, "Chorus pre-prepare cosine moment should be 0");
        float l = 0.0f, r = 0.0f;
        chorus->process(0.1f, ChorusMode::One, 0.5f, l, r, 1.0f,
                        false, true, true, ChorusTimingProfile::Shipping,
                        true, true, true, 0.5f, 1.0f, true);
        require(std::isfinite(l) && std::isfinite(r),
                "Chorus pre-prepare process produced non-finite output");
    }

    // Defensive filter helpers with low/zero/NaN sample rates (no inverted std::clamp UB).
    for (float badRate : { 0.0f, -1.0f, 0.05f, 10.0f, kNaNf, kInff })
    {
        const float g = YouKnowTestAccess::chorusOnePoleG(100.0f, badRate);
        require(std::isfinite(g), "Chorus::onePoleG non-finite on hostile rate");
        const auto sk = YouKnowTestAccess::chorusSallenKey(100.0f, 0.707f, badRate);
        require(std::isfinite(sk.a1) && std::isfinite(sk.a2) && std::isfinite(sk.a3)
                    && std::isfinite(sk.m0) && std::isfinite(sk.m1) && std::isfinite(sk.m2),
                "Chorus::sallenKeyCoefficients non-finite on hostile rate");
    }
    require(std::isfinite(YouKnowTestAccess::chorusOnePoleG(kNaNf, 48000.0f)),
            "Chorus::onePoleG non-finite on NaN cutoff");
    const auto skNaN = YouKnowTestAccess::chorusSallenKey(kNaNf, kNaNf, 48000.0f);
    require(std::isfinite(skNaN.a1) && std::isfinite(skNaN.a2) && std::isfinite(skNaN.a3)
                && std::isfinite(skNaN.m0) && std::isfinite(skNaN.m1) && std::isfinite(skNaN.m2),
            "Chorus::sallenKeyCoefficients non-finite on NaN cutoff/q");

    // Chorus::prepare(NaN / 0 / -1 / +Inf) & prepareSupportRates(NaN).
    auto chorus = std::make_unique<Chorus>();
    chorus->prepareSupportRates(kNaN, 1);
    chorus->prepare(kNaN);
    chorus->prepare(0.0);
    chorus->prepare(kInf);
    chorus->prepare(48000.0);

    float l = 0.0f, r = 0.0f;
    for (float bad : { kNaNf, kInff, -kInff, 1.0e20f })
    {
        chorus->process(bad, ChorusMode::Two, 0.5f, l, r);
        require(std::isfinite(l) && std::isfinite(r),
                "Chorus did not sanitize hostile audio input");
    }
    float peakL = 0.0f, peakR = 0.0f;
    for (int i = 0; i < 512; ++i)
    {
        chorus->process(0.2f * std::sin(0.05f * i), ChorusMode::Two, 0.25f, l, r);
        require(std::isfinite(l) && std::isfinite(r),
                "Chorus failed to recover after hostile input");
        if (i >= 256)
        {
            peakL = std::max(peakL, std::abs(l));
            peakR = std::max(peakR, std::abs(r));
        }
    }
    require(peakL > 0.05f && peakR > 0.05f && peakL < 10.0f && peakR < 10.0f,
            "Chorus did not recover to clean non-trivial stereo signal");
}

void testHeadphoneAndOutputNetworkAdversarial()
{
    // Pre-prepare lifecycle safety for HeadphoneOutput (no div-by-zero in setNoise/process).
    {
        HeadphoneOutput hp;
        require(hp.setNoise(298.15, 1.0), "HeadphoneOutput pre-prepare setNoise failed");
        for (bool dyn : { false, true })
        {
            hp.setAmplifierDynamics(dyn);
            const auto out = hp.process(0.5, -0.5, 0.2, -0.2, 0.1, -0.1, 0.3, -0.3);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "HeadphoneOutput pre-prepare process produced non-finite");
        }
        require(hp.prepare(48000.0, 32.0), "HeadphoneOutput prepare failed after pre-prepare use");
        for (double bad : { kNaN, kInf, -kInf })
        {
            const auto out = hp.process(bad, bad, bad, bad, bad, bad, bad, bad);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "HeadphoneOutput produced non-finite on non-finite input");
        }
        HeadphoneOutput cleanHp;
        require(cleanHp.prepare(48000.0, 32.0), "HeadphoneOutput clean prepare failed");
        require(cleanHp.setNoise(298.15, 1.0), "HeadphoneOutput clean setNoise failed");
        cleanHp.setAmplifierDynamics(true);
        double peakL = 0.0, peakR = 0.0, lateMaxErr = 0.0;
        for (int i = 0; i < 256; ++i)
        {
            const double inL = 0.3 * std::sin(0.1 * i);
            const double inR = -0.3 * std::cos(0.1 * i);
            const auto out = hp.process(inL, inR);
            const auto ref = cleanHp.process(inL, inR);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "HeadphoneOutput failed to recover to finite audio");
            if (i >= 192)
            {
                peakL = std::max(peakL, std::abs(out[0]));
                peakR = std::max(peakR, std::abs(out[1]));
                lateMaxErr = std::max(lateMaxErr,
                    std::max(std::abs(out[0] - ref[0]), std::abs(out[1] - ref[1])));
            }
        }
        require(peakL > 0.01 && peakR > 0.01 && lateMaxErr < 1.0e-3,
                "HeadphoneOutput did not recover to clean non-trivial signal");

        // Also verify finite huge-voltage spike stays finite without latching NaN.
        const auto spikeOut = hp.process(1.0e20, 1.0e20, 1.0e20, 1.0e20,
                                         1.0e20, 1.0e20, 1.0e20, 1.0e20);
        require(std::isfinite(spikeOut[0]) && std::isfinite(spikeOut[1]),
                "HeadphoneOutput produced non-finite on huge spike");
    }

    {
        OutputNetwork net;
        require(net.prepare(48000.0, {}), "OutputNetwork prepare failed");
        require(net.setNoise(298.15, 1.0), "OutputNetwork setNoise failed");
        for (double bad : { kNaN, kInf, -kInf })
        {
            const auto out = net.process(bad, bad, bad, bad);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "OutputNetwork produced non-finite on non-finite input");
        }
        OutputNetwork cleanNet;
        require(cleanNet.prepare(48000.0, {}), "OutputNetwork clean prepare failed");
        require(cleanNet.setNoise(298.15, 1.0), "OutputNetwork clean setNoise failed");
        double peakL = 0.0, peakR = 0.0, lateMaxErr = 0.0;
        for (int i = 0; i < 256; ++i)
        {
            const double inL = 0.3 * std::sin(0.1 * i);
            const double inR = -0.3 * std::cos(0.1 * i);
            const auto out = net.process(inL, inR);
            const auto ref = cleanNet.process(inL, inR);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "OutputNetwork failed to recover to finite audio");
            if (i >= 192)
            {
                peakL = std::max(peakL, std::abs(out[0]));
                peakR = std::max(peakR, std::abs(out[1]));
                lateMaxErr = std::max(lateMaxErr,
                    std::max(std::abs(out[0] - ref[0]), std::abs(out[1] - ref[1])));
            }
        }
        require(peakL > 0.01 && peakR > 0.01 && lateMaxErr < 1.0e-12,
                "OutputNetwork did not recover to clean non-trivial signal");

        const auto spikeOut = net.process(1.0e20, 1.0e20, 1.0e20, 1.0e20);
        require(std::isfinite(spikeOut[0]) && std::isfinite(spikeOut[1]),
                "OutputNetwork produced non-finite on huge spike");
    }
}

void testSubLevelAndCoupledMixerAdversarial()
{
    const auto coeffs = SubLevelDiodeLaw::prepareForwardCurrent(60000.0, 0.026, 8.0e-5, 0.6);
    for (double bad : { kNaN, kInf, -kInf, std::numeric_limits<double>::max(),
                        -std::numeric_limits<double>::max() })
    {
        const double slow = SubLevelDiodeLaw::forwardCurrent(bad, coeffs);
        const double fast = SubLevelDiodeLaw::forwardCurrentFast(bad, coeffs);
        require(std::isfinite(slow) && std::isfinite(fast),
                "SubLevelDiodeLaw forwardCurrent non-finite");
        require(std::isfinite(SubLevelDiodeLaw::exactGain(bad)),
                "SubLevelDiodeLaw exactGain non-finite");
        require(std::isfinite(SubLevelDiodeLaw::gain(bad)),
                "SubLevelDiodeLaw gain non-finite");
    }

    CoupledSubMixer mixer;
    const auto cal = CoupledSubMixer::evidenceCalibration();
    const auto prep = CoupledSubMixer::prepareCoefficients(cal, 1.0 / 48000.0);

    for (double bad : { kNaN, kInf, -kInf })
    {
        const auto s = CoupledSubMixer::solve(cal, bad, 5.0, bad, 1.0e-4, bad);
        require(std::isfinite(s.waveVolts) && std::isfinite(s.filterVolts),
                "CoupledSubMixer::solve non-finite");
        mixer.prime(cal, bad, bad, bad);
        require(std::isfinite(mixer.capacitorVolts()), "CoupledSubMixer::prime latched NaN");

        const auto r1 = mixer.process(cal, bad, 5.0, bad, 1.0 / 48000.0);
        require(std::isfinite(r1.filterVolts) && std::isfinite(mixer.capacitorVolts())
                    && std::isfinite(mixer.capacitorAmps()),
                "CoupledSubMixer::process latched non-finite");
        const auto r2 = mixer.process(cal, prep, bad, 5.0, bad);
        require(std::isfinite(r2.filterVolts) && std::isfinite(mixer.capacitorVolts())
                    && std::isfinite(mixer.capacitorAmps()),
                "CoupledSubMixer::process(prepared) latched non-finite");
        const auto r3 = mixer.processBandlimitedSwitch(cal, prep, bad, 5.0, bad);
        require(std::isfinite(r3.filterVolts) && std::isfinite(mixer.capacitorVolts())
                    && std::isfinite(mixer.capacitorAmps()),
                "CoupledSubMixer::processBandlimitedSwitch latched non-finite");
    }
    CoupledSubMixer cleanMixer;
    (void) cleanMixer.process(cal, 0.0, 5.0, 0.0, 1.0 / 48000.0);
    (void) cleanMixer.process(cal, prep, 0.0, 5.0, 0.0);
    (void) cleanMixer.processBandlimitedSwitch(cal, prep, 0.0, 5.0, 0.0);
    double peakFilter = 0.0;
    double lateMaxErr = 0.0;
    for (int i = 0; i < 256; ++i)
    {
        const double src = 5.0 * std::sin(0.1 * i);
        const double sub = ((i >> 3) & 1) ? 1.0 : 0.0;
        const auto r = mixer.process(cal, prep, src, 12.0, sub);
        const auto ref = cleanMixer.process(cal, prep, src, 12.0, sub);
        require(std::isfinite(r.filterVolts) && std::isfinite(mixer.capacitorVolts()),
                "CoupledSubMixer failed to recover to finite audio");
        if (i >= 192)
        {
            peakFilter = std::max(peakFilter, std::abs(r.filterVolts));
            lateMaxErr = std::max(lateMaxErr, std::abs(r.filterVolts - ref.filterVolts));
        }
    }
    require(peakFilter > 0.05 && lateMaxErr < 1.0e-12,
            "CoupledSubMixer did not recover to clean reference signal");
}

void testNoiseAndEvidenceVcaAdversarial()
{
    // NoiseC41LowPass
    for (double badRate : { 0.0, -48000.0, kNaN, kInf })
    {
        const auto c = NoiseC41LowPass::coefficients(badRate);
        require(std::isfinite(c.decay) && std::isfinite(c.currentWeight)
                    && std::isfinite(c.previousWeight),
                "NoiseC41LowPass::coefficients non-finite on hostile rate");
    }
    {
        NoiseC41LowPass lp;
        const auto c = NoiseC41LowPass::coefficients(48000.0);
        for (float bad : { kNaNf, kInff, -kInff })
        {
            const float y = lp.process(bad, bad, c);
            require(std::isfinite(y) && std::isfinite(lp.capacitorVoltage),
                    "NoiseC41LowPass latched non-finite");
        }
        NoiseC41LowPass cleanLp;
        float peak = 0.0f;
        float lateMaxErr = 0.0f;
        for (int i = 0; i < 256; ++i)
        {
            const float y = lp.process(0.1f, 0.5f, c);
            const float ref = cleanLp.process(0.1f, 0.5f, c);
            require(std::isfinite(y), "NoiseC41LowPass failed to recover");
            if (i >= 192)
            {
                peak = std::max(peak, std::abs(y));
                lateMaxErr = std::max(lateMaxErr, std::abs(y - ref));
            }
        }
        require(peak > 1.0e-3f && lateMaxErr < 1.0e-4f,
                "NoiseC41LowPass did not recover to clean reference signal");
    }

    // CommonVcaControlNoise
    for (double badRate : { 0.0, -48000.0, kNaN, kInf })
    {
        const auto c = CommonVcaControlNoise::coefficients(badRate);
        require(std::isfinite(c.decay) && std::isfinite(c.whiteRms)
                    && std::isfinite(c.innovationRms),
                "CommonVcaControlNoise::coefficients non-finite on hostile rate");
    }
    {
        CommonVcaControlNoise noise;
        const auto c = CommonVcaControlNoise::coefficients(48000.0);
        for (double bad : { kNaN, kInf, -kInf })
        {
            const double y = noise.process(c, bad, bad, bad);
            require(std::isfinite(y) && std::isfinite(noise.slowVolts),
                    "CommonVcaControlNoise latched non-finite");
        }
        double peak = 0.0;
        for (int i = 0; i < 64; ++i)
        {
            const double y = noise.process(c, 1.0, 0.1, -0.1);
            require(std::isfinite(y), "CommonVcaControlNoise failed to recover");
            peak = std::max(peak, std::abs(y));
        }
        require(peak > 0.0 && peak < 1.0,
                "CommonVcaControlNoise did not recover to non-trivial finite signal");
    }

    // EvidenceVcaCalibration & VcaJunctionTemperatureCircuit
    {
        const EvidenceVcaCalibration cal(10.0, 25.0);
        for (double bad : { kNaN, kInf, -kInf })
        {
            require(std::isfinite(cal.emitterAmps(bad)),
                    "EvidenceVcaCalibration::emitterAmps non-finite");
            require(std::isfinite(cal.gain(static_cast<float>(bad))),
                    "EvidenceVcaCalibration::gain non-finite");
        }

        const VcaJunctionTemperatureCircuit jt(10.0);
        VcaJunctionTemperatureCircuit::CurrentCache cache0 {}, cache1 {};
        for (double bad : { kNaN, kInf, -kInf })
        {
            const double q = jt.advance(bad, bad, 1.0 / 48000.0, bad, &cache0);
            require(std::isfinite(q), "VcaJunctionTemperatureCircuit::advance latched non-finite");

            const double qd = jt.advanceDriven(
                bad, 1.0 / 48000.0, bad, [bad](double) noexcept { return bad; }, 4, &cache0);
            require(std::isfinite(qd),
                    "VcaJunctionTemperatureCircuit::advanceDriven latched non-finite");

            double c0 = bad, c1 = 0.5, oc0 = 0.0, oe0 = 0.0, oc1 = 0.0, oe1 = 0.0;
            jt.advanceAndSamplePair(c0, bad, bad, cache0, oc0, oe0,
                                    c1, bad, 35.0, cache1, oc1, oe1, 1.0 / 48000.0);
            require(std::isfinite(c0) && std::isfinite(c1)
                        && std::isfinite(oc0) && std::isfinite(oe0)
                        && std::isfinite(oc1) && std::isfinite(oe1),
                    "VcaJunctionTemperatureCircuit::advanceAndSamplePair latched non-finite");
        }

        // Hostile seconds (including +Inf and huge finite 1e300) on non-settled finite charges.
        for (double badSec : { kNaN, kInf, -kInf, 0.0, -1.0, 1.0e300 })
        {
            VcaJunctionTemperatureCircuit::CurrentCache pCache0 {}, pCache1 {};
            double c0 = 0.25, c1 = 0.75, oc0 = 0.0, oe0 = 0.0, oc1 = 0.0, oe1 = 0.0;
            jt.advanceAndSamplePair(c0, 0.8, 25.0, pCache0, oc0, oe0,
                                    c1, 0.2, 35.0, pCache1, oc1, oe1, badSec);
            require(std::isfinite(c0) && std::isfinite(c1)
                        && std::isfinite(oc0) && std::isfinite(oe0)
                        && std::isfinite(oc1) && std::isfinite(oe1),
                    "advanceAndSamplePair latched non-finite on hostile seconds");

            // Verify clean recovery on normal step after hostile seconds.
            for (int i = 0; i < 64; ++i)
            {
                jt.advanceAndSamplePair(c0, 0.8, 25.0, pCache0, oc0, oe0,
                                        c1, 0.8, 35.0, pCache1, oc1, oe1, 1.0 / 48000.0);
            }
            require(std::isfinite(oc0) && oc0 > 0.05 && std::isfinite(oe0) && oe0 > 0.0
                        && std::isfinite(oc1) && oc1 > 0.05 && std::isfinite(oe1) && oe1 > 0.0,
                    "advanceAndSamplePair did not recover to clean non-trivial outputs");
        }

        std::array<double, 6> charges { kNaN, 0.1, kInf, -kInf, 0.5, 0.9 };
        std::array<double, 6> targets { kNaN, 0.8, 0.2, kNaN, kInf, 0.0 };
        std::array<double, 6> temps { kNaN, 25.0, 40.0, kInf, 50.0, 30.0 };
        std::array<VcaJunctionTemperatureCircuit::CurrentCache, 6> caches {};
        std::array<double, 6> outC {}, outE {};
        jt.advanceAndSampleSix(
            { &charges[0], &charges[1], &charges[2], &charges[3], &charges[4], &charges[5] },
            targets, temps,
            { &caches[0], &caches[1], &caches[2], &caches[3], &caches[4], &caches[5] },
            { &outC[0], &outC[1], &outC[2], &outC[3], &outC[4], &outC[5] },
            { &outE[0], &outE[1], &outE[2], &outE[3], &outE[4], &outE[5] },
            1.0 / 48000.0);
        for (std::size_t i = 0; i < 6; ++i)
            require(std::isfinite(charges[i]) && std::isfinite(outC[i]) && std::isfinite(outE[i]),
                    "VcaJunctionTemperatureCircuit::advanceAndSampleSix latched non-finite");

        for (double badSec : { kNaN, kInf, -kInf, 0.0, -1.0, 1.0e300 })
        {
            std::array<double, 6> sixCharges { 0.15, 0.25, 0.40, 0.55, 0.70, 0.85 };
            std::array<double, 6> sixTargets { 0.80, 0.75, 0.70, 0.65, 0.60, 0.55 };
            std::array<double, 6> sixTemps { 25.0, 28.0, 32.0, 36.0, 40.0, 44.0 };
            std::array<VcaJunctionTemperatureCircuit::CurrentCache, 6> sixCaches {};
            std::array<double, 6> sixOutC {}, sixOutE {};
            jt.advanceAndSampleSix(
                { &sixCharges[0], &sixCharges[1], &sixCharges[2],
                  &sixCharges[3], &sixCharges[4], &sixCharges[5] },
                sixTargets, sixTemps,
                { &sixCaches[0], &sixCaches[1], &sixCaches[2],
                  &sixCaches[3], &sixCaches[4], &sixCaches[5] },
                { &sixOutC[0], &sixOutC[1], &sixOutC[2],
                  &sixOutC[3], &sixOutC[4], &sixOutC[5] },
                { &sixOutE[0], &sixOutE[1], &sixOutE[2],
                  &sixOutE[3], &sixOutE[4], &sixOutE[5] },
                badSec);
            for (std::size_t i = 0; i < 6; ++i)
                require(std::isfinite(sixCharges[i]) && std::isfinite(sixOutC[i])
                            && std::isfinite(sixOutE[i]),
                        "advanceAndSampleSix latched non-finite on hostile seconds");

            for (int step = 0; step < 64; ++step)
            {
                jt.advanceAndSampleSix(
                    { &sixCharges[0], &sixCharges[1], &sixCharges[2],
                      &sixCharges[3], &sixCharges[4], &sixCharges[5] },
                    sixTargets, sixTemps,
                    { &sixCaches[0], &sixCaches[1], &sixCaches[2],
                      &sixCaches[3], &sixCaches[4], &sixCaches[5] },
                    { &sixOutC[0], &sixOutC[1], &sixOutC[2],
                      &sixOutC[3], &sixOutC[4], &sixOutC[5] },
                    { &sixOutE[0], &sixOutE[1], &sixOutE[2],
                      &sixOutE[3], &sixOutE[4], &sixOutE[5] },
                    1.0 / 48000.0);
            }
            for (std::size_t i = 0; i < 6; ++i)
                require(std::isfinite(sixOutC[i]) && sixOutC[i] > 0.05
                            && std::isfinite(sixOutE[i]) && sixOutE[i] > 0.0,
                        "advanceAndSampleSix did not recover to clean non-trivial outputs");
        }
    }
}

void testEngineAdversarial()
{
    for (double bad : { kNaN, kInf, -kInf, 1.0e20, -1.0e20 })
    {
        const double y = YouKnowTestAccess::zonedHermiteTanhUnchecked(bad);
        require(std::isfinite(y) && std::abs(y) <= 1.0,
                "zonedHermiteTanhUnchecked failed on hostile input");
    }

    auto engine = std::make_unique<YouKnowEngine>();
    engine->prepare(48000.0, 64, 1);

    // Exercise HPF Boost, Chorus Mode II, polyphonic chord, and hostile parameters.
    EngineParameters hostileParams {};
    hostileParams.highPass = HighPassMode::Boost;
    hostileParams.chorus = ChorusMode::Two;
    hostileParams.cutoff = kNaNf;
    hostileParams.resonance = kInff;
    hostileParams.subLevel = -kInff;
    hostileParams.volume = kNaNf;
    engine->setParameters(hostileParams);
    engine->noteOn(48, 110);
    engine->noteOn(60, 100);
    engine->noteOn(67, 96);

    std::array<float, 64> left {}, right {};
    for (int block = 0; block < 4; ++block)
    {
        engine->process(left.data(), right.data(), 64);
        for (std::size_t i = 0; i < 64; ++i)
            require(std::isfinite(left[i]) && std::isfinite(right[i]),
                    "YouKnowEngine produced non-finite output on hostile parameters");
    }

    // Restore clean musical parameters and assert recovery to non-trivial stereo audio.
    EngineParameters cleanParams {};
    cleanParams.highPass = HighPassMode::Boost;
    cleanParams.chorus = ChorusMode::Two;
    cleanParams.sawEnabled = true;
    cleanParams.pulseEnabled = true;
    cleanParams.subLevel = 0.5f;
    cleanParams.cutoff = 0.75f;
    cleanParams.resonance = 0.25f;
    cleanParams.volume = 0.8f;
    engine->setParameters(cleanParams);
    engine->noteOn(64, 115);

    float peakL = 0.0f, peakR = 0.0f;
    for (int block = 0; block < 16; ++block)
    {
        engine->process(left.data(), right.data(), 64);
        for (std::size_t i = 0; i < 64; ++i)
        {
            require(std::isfinite(left[i]) && std::isfinite(right[i]),
                    "YouKnowEngine produced non-finite output during recovery");
            peakL = std::max(peakL, std::abs(left[i]));
            peakR = std::max(peakR, std::abs(right[i]));
        }
    }
    require(peakL > 1.0e-3f && peakR > 1.0e-3f && peakL < 10.0f && peakR < 10.0f,
            "YouKnowEngine did not recover to clean non-trivial stereo audio");

    engine->noteOff(48);
    engine->noteOff(60);
    engine->noteOff(64);
    engine->noteOff(67);
    for (int block = 0; block < 8; ++block)
    {
        engine->process(left.data(), right.data(), 64);
        for (std::size_t i = 0; i < 64; ++i)
            require(std::isfinite(left[i]) && std::isfinite(right[i]),
                    "YouKnowEngine produced non-finite output during release");
    }
}
} // namespace

int main()
{
    try
    {
        testStructBudget();
        testWrightOmegaAdversarial();
        testVcaControlAdversarial();
        testHighPassSwitchAdversarial();
        testChorusAdversarial();
        testHeadphoneAndOutputNetworkAdversarial();
        testSubLevelAndCoupledMixerAdversarial();
        testNoiseAndEvidenceVcaAdversarial();
        testEngineAdversarial();
        std::cout << "YouKnow adversarial hardening tests passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
