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
    static_assert(sizeof(YouKnowEngine) <= 673904,
                  "YouKnowEngine grew beyond baseline Rack 660 KiB budget");
    static_assert(alignof(YouKnowEngine) == 8,
                  "YouKnowEngine alignment must remain 8 bytes for Rack heap");
    static_assert(alignof(Chorus) == 8,
                  "Chorus alignment must remain 8 bytes for Rack heap");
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
    for (double bad : { kNaN, kInf, -kInf, 1.0e20 })
    {
        const double out = hpf.process(bad, 0, clip);
        require(std::isfinite(out), "HighPassSwitch did not sanitize hostile input");
    }
    // Verify clean recovery after hostile inputs.
    double last = 0.0;
    for (int i = 0; i < 64; ++i)
    {
        last = hpf.process(0.25 * std::sin(0.1 * i), 0, clip);
        require(std::isfinite(last), "HighPassSwitch did not recover to finite audio");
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
        require(std::isfinite(sk.damping) && std::isfinite(sk.a1)
                    && std::isfinite(sk.a2) && std::isfinite(sk.a3),
                "Chorus::sallenKeyCoefficients non-finite on hostile rate");
    }
    require(std::isfinite(YouKnowTestAccess::chorusOnePoleG(kNaNf, 48000.0f)),
            "Chorus::onePoleG non-finite on NaN cutoff");
    const auto skNaN = YouKnowTestAccess::chorusSallenKey(kNaNf, kNaNf, 48000.0f);
    require(std::isfinite(skNaN.damping) && std::isfinite(skNaN.a1)
                && std::isfinite(skNaN.a2) && std::isfinite(skNaN.a3),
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
    for (int i = 0; i < 128; ++i)
    {
        chorus->process(0.2f * std::sin(0.05f * i), ChorusMode::Two, 0.25f, l, r);
        require(std::isfinite(l) && std::isfinite(r),
                "Chorus failed to recover after hostile input");
    }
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
        for (double bad : { kNaN, kInf, -kInf, 1.0e20 })
        {
            const auto out = hp.process(bad, bad, bad, bad, bad, bad, bad, bad);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "HeadphoneOutput produced non-finite on hostile input");
        }
        for (int i = 0; i < 64; ++i)
        {
            const auto out = hp.process(0.3 * std::sin(0.1 * i), -0.3 * std::cos(0.1 * i));
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "HeadphoneOutput failed to recover to finite audio");
        }
    }

    {
        OutputNetwork net;
        require(net.prepare(48000.0, {}), "OutputNetwork prepare failed");
        require(net.setNoise(298.15, 1.0), "OutputNetwork setNoise failed");
        for (double bad : { kNaN, kInf, -kInf, 1.0e20 })
        {
            const auto out = net.process(bad, bad, bad, bad);
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "OutputNetwork produced non-finite on hostile input");
        }
        for (int i = 0; i < 64; ++i)
        {
            const auto out = net.process(0.3 * std::sin(0.1 * i), -0.3 * std::cos(0.1 * i));
            require(std::isfinite(out[0]) && std::isfinite(out[1]),
                    "OutputNetwork failed to recover to finite audio");
        }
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
    CoupledSubMixer::Calibration cal;
    cal.diodeSlopeVolts = 0.026;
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
    for (int i = 0; i < 64; ++i)
    {
        const auto r = mixer.process(cal, prep, 1.0, 5.0, (i & 1) ? 1.0 : 0.0);
        require(std::isfinite(r.filterVolts) && std::isfinite(mixer.capacitorVolts()),
                "CoupledSubMixer failed to recover to finite audio");
    }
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
        for (int i = 0; i < 32; ++i)
        {
            const float y = lp.process(0.1f, 0.5f, c);
            require(std::isfinite(y), "NoiseC41LowPass failed to recover");
        }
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
        for (int i = 0; i < 32; ++i)
        {
            const double y = noise.process(c, 1.0, 0.1, -0.1);
            require(std::isfinite(y), "CommonVcaControlNoise failed to recover");
        }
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
    engine->noteOn(60, 100);
    std::array<float, 64> left {}, right {};
    engine->process(left.data(), right.data(), 64);
    for (std::size_t i = 0; i < 64; ++i)
        require(std::isfinite(left[i]) && std::isfinite(right[i]),
                "YouKnowEngine produced non-finite output");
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
