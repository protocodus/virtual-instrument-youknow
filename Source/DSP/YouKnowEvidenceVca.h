#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"
#include "ProtocodusDSP/Math/Simd.h"
#include "YouKnowWrightOmega.h"

#include <array>

// advance() sits on every voice slot's interval path. Its settled check must
// not cost it the inlining the bare integrator gets.
#if defined(_MSC_VER)
#define YOUKNOW_VCA_ALWAYS_INLINE __forceinline
#define YOUKNOW_VCA_NOINLINE __declspec(noinline)
#elif defined(__clang__) || defined(__GNUC__)
#define YOUKNOW_VCA_ALWAYS_INLINE __attribute__((always_inline))
#define YOUKNOW_VCA_NOINLINE __attribute__((noinline))
#else
#define YOUKNOW_VCA_ALWAYS_INLINE
#define YOUKNOW_VCA_NOINLINE
#endif

namespace youknow
{
// Conditional nominal Tr20/BA662 calibration, not an original-unit fit.
// Roland p.13: R106 10k, R105 22k and grounded-base Tr20; p.18 sets
// TP7 to +.25...+.27V. Tr20 is one of the listed 2SA1015-class PNPs.
// Reuse the named 25C Toshiba specimen already used by Tr18/Tr22:
// beta200, Vbe=.61V at Ic=.6509655627mA. Its extrapolation to quiet currents
// replaces the compatibility knee, not the ROM envelope or a measured
// original BA662 low-current-gm law. Current-mirror ratio remains 1:1.
// https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=13
// https://media.digikey.com/PDF/Data%20Sheets/Toshiba%20PDFs/2SA1015.pdf#page=2
class EvidenceVcaCalibration
{
public:
    static constexpr double thermalVolts = 1.380649e-23 * 298.15 / 1.602176634e-19;
    static constexpr double beta = 200.0;
    static constexpr double referenceVbe = .61;
    // Conservative horizontal shift of Toshiba's -25/25/100C VBE curves
    // (p.2), applied to the already named 25C specimen. This is not an
    // installed Tr20 temperature measurement. Beta remains the named200
    // prior; changing only Vt while freezing Is would give the wrong sign.
    static constexpr double referenceVbeVoltsPerCelsius = -.0016;
    static constexpr double referenceCollectorAmps = .0006509655627366167;
    static constexpr double standoffVolts = .26;
    static constexpr double inputOhms = 10000;
    static constexpr double emitterOhms = 22000;
    static constexpr double outputLoadOhms = 47000;
    static constexpr int tableSteps = 4096;

    // Offline-generated immutable data for targets without static constructors.
    constexpr EvidenceVcaCalibration(double span, double thermal, double reference,
        double peak, double headroom, double serviceGain,
        const std::array<float, tableSteps + 1>& gain) noexcept
        : span_(span), thermalVolts_(thermal), referenceVbe_(reference),
          peakEmitterAmps_(peak), headroom_(headroom), serviceGain_(serviceGain),
          gain_(gain)
    {
    }

    explicit EvidenceVcaCalibration(double spanVolts, double celsius = 25.0) noexcept
        : span_(spanVolts), thermalVolts_(thermalVolts * ((celsius + 273.15) / 298.15)),
          referenceVbe_(referenceVbe + referenceVbeVoltsPerCelsius * (celsius - 25.0))
    {
        peakEmitterAmps_ = emitterAmps(1);
        for (int index = 0; index <= tableSteps; ++index)
            gain_[static_cast<std::size_t>(index)] = static_cast<float>(
                emitterAmps(static_cast<double>(index) / tableSteps) / peakEmitterAmps_);
        // Bank3 stored SUSTAIN reaches physical4064, ENV peaks at4095.
        // Set the fixed input divider to the actual service current and
        // TP19=2.4Vpeak -> TP8=3Vpeak, preserving the bare-pair tanh law.
        const double sustainCurrent = collectorAmps(4064.0 / 4095.0);
        headroom_ = 2.4 / protocodus::dsp::math::Atanh(3.0 / (outputLoadOhms * sustainCurrent));
        serviceGain_ = 3.0 / (headroom_ * protocodus::dsp::math::Tanh(2.4 / headroom_)
                            * gain(4064.0f / 4095.0f));
    }

    [[nodiscard]] double emitterAmps(double control) const noexcept
    {
        const double safeControl = protocodus::dsp::math::IsFinite(control)
            ? protocodus::dsp::math::Clamp(control, 0.0, 1.0) : 0.0;
        const double supply = standoffVolts + safeControl * span_;
        const double logIs = protocodus::dsp::math::Log(referenceCollectorAmps * (1 + 1 / beta))
                           - referenceVbe_ / thermalVolts_;
        // Solve voltage-domain KCL in logarithmic current. Bounded work runs
        // only at construction/calibration; the callback uses gain_'s lerp.
        double logarithm = protocodus::dsp::math::Log(protocodus::dsp::math::Max(supply / (inputOhms + emitterOhms), 1e-30));
        for (int iteration = 0; iteration < 24; ++iteration)
        {
            const double current = protocodus::dsp::math::Exp(logarithm);
            const double residual = (inputOhms + emitterOhms) * current
                + thermalVolts_ * (logarithm - logIs) - supply;
            const double step = residual / ((inputOhms + emitterOhms) * current + thermalVolts_);
            logarithm -= step;
            if (protocodus::dsp::math::Abs(step) < 1e-14) break;
        }
        return protocodus::dsp::math::Exp(logarithm);
    }
    [[nodiscard]] double collectorAmps(double control) const noexcept
    {
        return emitterAmps(control) * beta / (beta + 1);
    }
    [[nodiscard]] float gain(float control) const noexcept
    {
        // Retain the existing declared off-current/voice-retirement policy.
        if (!(control > .001f)) return 0;
        const double position = protocodus::dsp::math::Clamp(static_cast<double>(control), 0.0, 1.0) * tableSteps;
        const auto index = static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(position), tableSteps - 1));
        return gain_[index] + static_cast<float>(position - static_cast<double>(index)) * (gain_[index + 1] - gain_[index]);
    }
    [[nodiscard]] double turnOnVolts() const noexcept
    {
        const double emitterReference = referenceCollectorAmps * (1 + 1 / beta);
        return referenceVbe_ - thermalVolts_ * protocodus::dsp::math::Log(
            emitterReference * (inputOhms + emitterOhms) / thermalVolts_) - standoffVolts;
    }
    [[nodiscard]] double headroomVolts() const noexcept { return headroom_; }
    [[nodiscard]] double serviceGain() const noexcept { return serviceGain_; }
    [[nodiscard]] double referenceTailAmps() const noexcept { return peakEmitterAmps_ * beta / (beta + 1); }
    [[nodiscard]] double spanVolts() const noexcept { return span_; }

private:
    double span_;
    double thermalVolts_;
    double referenceVbe_;
    double peakEmitterAmps_ {};
    double headroom_ {};
    double serviceGain_ {};
    std::array<float, tableSteps + 1> gain_ {};
};

// Prepared, thermal-only physical C58 circuit. The original control solver
// stores equivalent settled CV u. Here q=(V_C58-.26V)/span is retained instead:
// temperature can change the emitter current without changing capacitor
// charge. R105*Ie + Vbe(Ie,T) = .26 + span*q, followed by
// C58*span*dq/dt = span*(target-q)/R106 - Ie.
// No BA662 gm temperature factor lives here; the signal pair's existing
// T_service/T factor is applied once downstream of C59.
// Shared tables are prepared before processing. 1C Hermite interpolation spans the
// engine's entire 25..63C Character/gradient domain, without callback solves.
class VcaJunctionTemperatureCircuit
{
public:
    static constexpr int minimumCelsius = 25;
    static constexpr int maximumCelsius = 64;
    static constexpr int tableSteps = 8192;
    static constexpr double minimumCharge = -.01;
    static constexpr double maximumCharge = 1.01;
    static constexpr double capacitanceFarads = .1e-6;
    static constexpr int omegaSteps = 2048;
    static constexpr double omegaMin = -16.0;
    static constexpr double omegaMax = 240.0;
    static constexpr double omegaStep = (omegaMax - omegaMin) / omegaSteps;
    static constexpr double omegaInvStep = omegaSteps / (omegaMax - omegaMin);
    struct CurrentCache
    {
        double celsius {}, span {};
        double vtOverR {}, vSlope {}, vOffset {};
        bool valid {};
        // advance() is a pure function of its inputs and the circuit. When an
        // interval returns its own starting charge (a settled card at a held
        // target), the next interval with the same inputs would too.
        double settledCharge {}, settledTarget {}, settledSeconds {}, settledCelsius {},
            settledSpan {};
        bool settled {};
        double lastCharge {}, lastEmitter {};
        bool lastValid {};
        double lastHighV {}, lastHighW {}, lastHighD1 {}, lastHighD2 {}, lastHighD3 {};
        double lastLowV {}, lastLowExpV {};
    };
    struct OmegaNode
    {
        double value {};
        double scaledSlope {};
    };
public:

    constexpr VcaJunctionTemperatureCircuit(double span,
        const std::array<OmegaNode, omegaSteps + 1>& omegaTable) noexcept
        : span_(span), inverseSpanCapacitance_(1.0 / (span * capacitanceFarads)),
          omegaTable_(omegaTable)
    {
    }

    explicit VcaJunctionTemperatureCircuit(double span) noexcept
        : span_(span), inverseSpanCapacitance_(1.0 / (span * capacitanceFarads))
    {
        for (int index = 0; index <= omegaSteps; ++index)
        {
            const double v = omegaMin + static_cast<double>(index) * omegaStep;
            const double y = wrightOmega(v);
            omegaTable_[static_cast<std::size_t>(index)] = {
                y, omegaStep * y / (1.0 + y)
            };
        }
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double emitterAmpsAtCharge(double charge, double celsius,
                                            CurrentCache* cache = nullptr) const noexcept
    {
        return cache ? sampleCached(charge, celsius, *cache) : sample(charge, celsius, true);
    }
    [[nodiscard]] double emitterAmpsAtControl(double control, double celsius) const noexcept
    {
        return sample(control, celsius, false);
    }
    [[nodiscard]] double chargeAtControl(double control, double celsius) const noexcept
    {
        return control - EvidenceVcaCalibration::inputOhms
            * emitterAmpsAtControl(control, celsius) / span_;
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double controlAtCharge(double charge, double celsius,
                                         CurrentCache* cache = nullptr) const noexcept
    {
        return charge + EvidenceVcaCalibration::inputOhms
            * emitterAmpsAtCharge(charge, celsius, cache) / span_;
    }
    template<class Drive>
    [[nodiscard]] double advanceDriven(
        double charge, double seconds, double celsius,
        const Drive& drive, int steps,
        CurrentCache* cache = nullptr) const noexcept
    {
        if (!protocodus::dsp::math::IsFinite(charge))
            charge = 0.0;
        if (!protocodus::dsp::math::IsFinite(seconds) || !(seconds > 0.0))
            return charge;
        const double safeCelsius = protocodus::dsp::math::IsFinite(celsius) ? celsius : 25.0;
        const int stepCount = protocodus::dsp::math::Max(steps, 1);
        const double dt = stepCount == 1 ? seconds : seconds / stepCount;
        // Hoist thermal/geometry mapping once across all RK4 stages and steps,
        // avoiding per-stage cache validation and lastCharge writes.
        double vtOverR {}, vSlope {}, vOffset {};
        if (cache)
        {
            ensureMapping(safeCelsius, *cache);
            vtOverR = cache->vtOverR;
            vSlope = cache->vSlope;
            vOffset = cache->vOffset;
        }
        else
        {
            const auto mapping = mappingFor(safeCelsius, EvidenceVcaCalibration::emitterOhms);
            vtOverR = mapping.vtOverR;
            vSlope = mapping.vSlope;
            vOffset = mapping.vOffset;
        }
        for (int step = 0; step < stepCount; ++step)
        {
            const double t = step * dt;
            const double a = evalDerivative(charge, drive(t), vtOverR, vSlope, vOffset, cache);
            const double b = evalDerivative(charge + .5 * dt * a, drive(t + .5 * dt), vtOverR, vSlope, vOffset, cache);
            const double c = evalDerivative(charge + .5 * dt * b, drive(t + .5 * dt), vtOverR, vSlope, vOffset, cache);
            const double d = evalDerivative(charge + dt * c, drive(t + dt), vtOverR, vSlope, vOffset, cache);
            const double next = charge + dt * (a + 2*b + 2*c + d) * (1.0 / 6.0);
            charge = protocodus::dsp::math::IsFinite(next)
                ? protocodus::dsp::math::Clamp(next, minimumCharge, maximumCharge)
                : 0.0;
        }
        return charge;
    }
    [[nodiscard]] double advance(double charge, double target, double seconds,
                                 double celsius, CurrentCache* cache = nullptr) const noexcept
    {
        if (!protocodus::dsp::math::IsFinite(charge))
            charge = 0.0;
        const double clampedTarget = protocodus::dsp::math::IsFinite(target)
            ? protocodus::dsp::math::Clamp(target, 0.0, 1.0) : 0.0;
        const double safeCelsius = protocodus::dsp::math::IsFinite(celsius) ? celsius : 25.0;
        if (!protocodus::dsp::math::IsFinite(seconds) || !(seconds > 0.0))
            return charge;
        const auto same = [](double a, double b) noexcept {
            return a == b && (protocodus::dsp::math::BitsOf(a) >> 63) == (protocodus::dsp::math::BitsOf(b) >> 63);
        };
        if (cache && cache->settled && same(charge, cache->settledCharge)
            && same(clampedTarget, cache->settledTarget) && same(seconds, cache->settledSeconds)
            && same(safeCelsius, cache->settledCelsius) && cache->settledSpan == span_)
            return charge;
        const double result = advanceUncached(charge, clampedTarget, seconds, safeCelsius, cache);
        if (cache)
        {
            // Recorded only at a fixed point, so a card that is still moving
            // pays one comparison here and nothing more.
            cache->settled = same(result, charge);
            if (cache->settled)
            {
                cache->settledCharge = charge; cache->settledTarget = clampedTarget;
                cache->settledSeconds = seconds; cache->settledCelsius = safeCelsius;
                cache->settledSpan = span_;
            }
        }
        return result;
    }
    YOUKNOW_VCA_NOINLINE void advanceAndSample(
        double& charge, double target, double seconds, double celsius,
        CurrentCache& cache, double& outControl, double& outEmitter) const noexcept
    {
        charge = advance(charge, target, seconds, celsius, &cache);
        outEmitter = emitterAmpsAtCharge(charge, celsius, &cache);
        outControl = charge + EvidenceVcaCalibration::inputOhms * outEmitter / span_;
    }
    YOUKNOW_VCA_NOINLINE void advanceAndSamplePair(
        double& charge0, double target0, double celsius0, CurrentCache& cache0,
        double& outControl0, double& outEmitter0,
        double& charge1, double target1, double celsius1, CurrentCache& cache1,
        double& outControl1, double& outEmitter1,
        double seconds) const noexcept
    {
        using Double2 = protocodus::dsp::math::Double2;
        if (!protocodus::dsp::math::IsFinite(charge0)) charge0 = 0.0;
        if (!protocodus::dsp::math::IsFinite(charge1)) charge1 = 0.0;
        if (!protocodus::dsp::math::IsFinite(celsius0)) celsius0 = 25.0;
        if (!protocodus::dsp::math::IsFinite(celsius1)) celsius1 = 25.0;
        const double clamped0 = protocodus::dsp::math::IsFinite(target0)
            ? protocodus::dsp::math::Clamp(target0, 0.0, 1.0) : 0.0;
        const double clamped1 = protocodus::dsp::math::IsFinite(target1)
            ? protocodus::dsp::math::Clamp(target1, 0.0, 1.0) : 0.0;
        const auto same = [](double a, double b) noexcept {
            return a == b && (protocodus::dsp::math::BitsOf(a) >> 63) == (protocodus::dsp::math::BitsOf(b) >> 63);
        };
        const bool settled0 = cache0.settled && same(charge0, cache0.settledCharge)
            && same(clamped0, cache0.settledTarget) && same(seconds, cache0.settledSeconds)
            && same(celsius0, cache0.settledCelsius) && cache0.settledSpan == span_;
        const bool settled1 = cache1.settled && same(charge1, cache1.settledCharge)
            && same(clamped1, cache1.settledTarget) && same(seconds, cache1.settledSeconds)
            && same(celsius1, cache1.settledCelsius) && cache1.settledSpan == span_;
        if (settled0 && settled1)
        {
            outEmitter0 = emitterAmpsAtCharge(charge0, celsius0, &cache0);
            outControl0 = charge0 + EvidenceVcaCalibration::inputOhms * outEmitter0 / span_;
            outEmitter1 = emitterAmpsAtCharge(charge1, celsius1, &cache1);
            outControl1 = charge1 + EvidenceVcaCalibration::inputOhms * outEmitter1 / span_;
            return;
        }
        if (!protocodus::dsp::math::IsFinite(seconds) || !(seconds > 0.0)
            || !(seconds <= 1.0e6) || settled0 || settled1
            || needsMultiStepCharge(charge0, clamped0, seconds, celsius0)
            || needsMultiStepCharge(charge1, clamped1, seconds, celsius1))
        {
            advanceAndSample(charge0, clamped0, seconds, celsius0, cache0, outControl0, outEmitter0);
            advanceAndSample(charge1, clamped1, seconds, celsius1, cache1, outControl1, outEmitter1);
            return;
        }

        ensureMapping(celsius0, cache0);
        ensureMapping(celsius1, cache1);
        const Double2 vtOverR = Double2::Of(cache0.vtOverR, cache1.vtOverR);
        const Double2 vSlope = Double2::Of(cache0.vSlope, cache1.vSlope);
        const Double2 vOffset = Double2::Of(cache0.vOffset, cache1.vOffset);
        const Double2 qMin = Double2::Splat(minimumCharge);
        const Double2 qMax = Double2::Splat(maximumCharge);
        const Double2 tVec = Double2::Of(clamped0, clamped1);
        constexpr double inverseInputTime =
            1.0 / (EvidenceVcaCalibration::inputOhms * capacitanceFarads);
        const Double2 invInTime = Double2::Splat(inverseInputTime);
        const Double2 invSpanCap = Double2::Splat(inverseSpanCapacitance_);

        const auto evalDerivPair = [&](Double2 q) noexcept -> Double2 {
            const Double2 clampedQ = protocodus::dsp::math::Clamp(q, qMin, qMax);
            const Double2 v = protocodus::dsp::math::MulAdd(vOffset, vSlope, clampedQ);
            const Double2 emitterAmps = vtOverR * evalOmegaPair(v, cache0, cache1);
            return (tVec - q) * invInTime - emitterAmps * invSpanCap;
        };

        const Double2 q0 = Double2::Of(charge0, charge1);
        const Double2 a = evalDerivPair(q0);
        const Double2 halfDt = Double2::Splat(0.5 * seconds);
        const Double2 b = evalDerivPair(protocodus::dsp::math::MulAdd(q0, halfDt, a));
        const Double2 c = evalDerivPair(protocodus::dsp::math::MulAdd(q0, halfDt, b));
        const Double2 d = evalDerivPair(protocodus::dsp::math::MulAdd(q0, Double2::Splat(seconds), c));
        const Double2 sum = (a + 2.0 * b) + (2.0 * c + d);
        const Double2 qNext = protocodus::dsp::math::Clamp(
            protocodus::dsp::math::MulAdd(q0, Double2::Splat(seconds * (1.0 / 6.0)), sum),
            qMin, qMax);

        const Double2 emitterNext = vtOverR * evalOmegaPair(
            protocodus::dsp::math::MulAdd(vOffset, vSlope, qNext), cache0, cache1);

        commitPairOutputs(charge0, clamped0, celsius0, cache0, outControl0, outEmitter0, qNext[0], emitterNext[0], seconds);
        commitPairOutputs(charge1, clamped1, celsius1, cache1, outControl1, outEmitter1, qNext[1], emitterNext[1], seconds);
    }
    YOUKNOW_VCA_NOINLINE void advanceAndSampleSix(
        std::array<double*, 6> charges,
        std::array<double, 6> targets,
        std::array<double, 6> celsiusValues,
        std::array<CurrentCache*, 6> caches,
        std::array<double*, 6> outControls,
        std::array<double*, 6> outEmitters,
        double seconds) const noexcept
    {
        using Double2 = protocodus::dsp::math::Double2;
        const auto same = [](double a, double b) noexcept {
            return a == b && (protocodus::dsp::math::BitsOf(a) >> 63) == (protocodus::dsp::math::BitsOf(b) >> 63);
        };
        std::array<double, 6> clamped {};
        std::array<bool, 6> settled {};
        bool allSettled = true;
        bool anySettledOrMulti = !protocodus::dsp::math::IsFinite(seconds)
            || !(seconds > 0.0) || !(seconds <= 1.0e6);
        for (std::size_t i = 0; i < 6; ++i)
        {
            if (!protocodus::dsp::math::IsFinite(*charges[i]))
                *charges[i] = 0.0;
            if (!protocodus::dsp::math::IsFinite(celsiusValues[i]))
                celsiusValues[i] = 25.0;
            clamped[i] = protocodus::dsp::math::IsFinite(targets[i])
                ? protocodus::dsp::math::Clamp(targets[i], 0.0, 1.0) : 0.0;
            const auto& cache = *caches[i];
            settled[i] = cache.settled && same(*charges[i], cache.settledCharge)
                && same(clamped[i], cache.settledTarget) && same(seconds, cache.settledSeconds)
                && same(celsiusValues[i], cache.settledCelsius) && cache.settledSpan == span_;
            allSettled = allSettled && settled[i];
            anySettledOrMulti = anySettledOrMulti || settled[i]
                || needsMultiStepCharge(*charges[i], clamped[i], seconds, celsiusValues[i]);
        }
        if (allSettled)
        {
            for (std::size_t i = 0; i < 6; ++i)
            {
                const double em = emitterAmpsAtCharge(*charges[i], celsiusValues[i], caches[i]);
                *outEmitters[i] = em;
                *outControls[i] = *charges[i] + EvidenceVcaCalibration::inputOhms * em / span_;
            }
            return;
        }
        if (anySettledOrMulti)
        {
            for (std::size_t p = 0; p < 3; ++p)
            {
                const std::size_t i0 = 2 * p;
                const std::size_t i1 = i0 + 1;
                advanceAndSamplePair(
                    *charges[i0], clamped[i0], celsiusValues[i0], *caches[i0], *outControls[i0], *outEmitters[i0],
                    *charges[i1], clamped[i1], celsiusValues[i1], *caches[i1], *outControls[i1], *outEmitters[i1],
                    seconds);
            }
            return;
        }

        std::array<Double2, 3> vtOverR {}, vSlope {}, vOffset {}, tVec {}, q0 {};
        for (std::size_t i = 0; i < 6; ++i)
            ensureMapping(celsiusValues[i], *caches[i]);
        for (std::size_t p = 0; p < 3; ++p)
        {
            const auto& c0 = *caches[2 * p];
            const auto& c1 = *caches[2 * p + 1];
            vtOverR[p] = Double2::Of(c0.vtOverR, c1.vtOverR);
            vSlope[p] = Double2::Of(c0.vSlope, c1.vSlope);
            vOffset[p] = Double2::Of(c0.vOffset, c1.vOffset);
            tVec[p] = Double2::Of(clamped[2 * p], clamped[2 * p + 1]);
            q0[p] = Double2::Of(*charges[2 * p], *charges[2 * p + 1]);
        }

        const Double2 qMin = Double2::Splat(minimumCharge);
        const Double2 qMax = Double2::Splat(maximumCharge);
        constexpr double inverseInputTime =
            1.0 / (EvidenceVcaCalibration::inputOhms * capacitanceFarads);
        const Double2 invInTime = Double2::Splat(inverseInputTime);
        const Double2 invSpanCap = Double2::Splat(inverseSpanCapacitance_);

        const auto evalDeriv = [&](std::size_t p, Double2 q) noexcept -> Double2 {
            const Double2 clampedQ = protocodus::dsp::math::Clamp(q, qMin, qMax);
            const Double2 v = protocodus::dsp::math::MulAdd(vOffset[p], vSlope[p], clampedQ);
            const Double2 emitterAmps = vtOverR[p] * evalOmegaPair(v, *caches[2 * p], *caches[2 * p + 1]);
            return (tVec[p] - q) * invInTime - emitterAmps * invSpanCap;
        };

        std::array<Double2, 3> a {}, b {}, c {}, d {}, qNext {}, emitterNext {};
        const Double2 halfDt = Double2::Splat(0.5 * seconds);
        const Double2 fullDt = Double2::Splat(seconds);
        const Double2 rkScale = Double2::Splat(seconds * (1.0 / 6.0));
        for (std::size_t p = 0; p < 3; ++p)
            a[p] = evalDeriv(p, q0[p]);
        for (std::size_t p = 0; p < 3; ++p)
            b[p] = evalDeriv(p, protocodus::dsp::math::MulAdd(q0[p], halfDt, a[p]));
        for (std::size_t p = 0; p < 3; ++p)
            c[p] = evalDeriv(p, protocodus::dsp::math::MulAdd(q0[p], halfDt, b[p]));
        for (std::size_t p = 0; p < 3; ++p)
            d[p] = evalDeriv(p, protocodus::dsp::math::MulAdd(q0[p], fullDt, c[p]));
        for (std::size_t p = 0; p < 3; ++p)
        {
            const Double2 sum = (a[p] + 2.0 * b[p]) + (2.0 * c[p] + d[p]);
            qNext[p] = protocodus::dsp::math::Clamp(
                protocodus::dsp::math::MulAdd(q0[p], rkScale, sum), qMin, qMax);
        }
        for (std::size_t p = 0; p < 3; ++p)
        {
            emitterNext[p] = vtOverR[p] * evalOmegaPair(
                protocodus::dsp::math::MulAdd(vOffset[p], vSlope[p], qNext[p]),
                *caches[2 * p], *caches[2 * p + 1]);
        }
        for (std::size_t p = 0; p < 3; ++p)
        {
            const std::size_t i0 = 2 * p;
            const std::size_t i1 = i0 + 1;
            commitPairOutputs(*charges[i0], clamped[i0], celsiusValues[i0], *caches[i0],
                *outControls[i0], *outEmitters[i0], qNext[p][0], emitterNext[p][0], seconds);
            commitPairOutputs(*charges[i1], clamped[i1], celsiusValues[i1], *caches[i1],
                *outControls[i1], *outEmitters[i1], qNext[p][1], emitterNext[p][1], seconds);
        }
    }
private:
    [[nodiscard]] bool needsMultiStepCharge(
        double charge, double clampedTarget, double seconds, double celsius) const noexcept
    {
        if (!(charge < .08 && clampedTarget > charge))
            return false;
        const double thermal = EvidenceVcaCalibration::thermalVolts
            * ((protocodus::dsp::math::Clamp(celsius, 25.0, 64.0) + 273.15) / 298.15);
        return seconds * (clampedTarget - charge)
            / (EvidenceVcaCalibration::inputOhms * capacitanceFarads)
                > .5 * thermal / span_;
    }
    YOUKNOW_VCA_ALWAYS_INLINE void commitPairOutputs(
        double& charge, double clampedTarget, double celsius, CurrentCache& cache,
        double& outControl, double& outEmitter, double nq, double em, double seconds) const noexcept
    {
        if (!protocodus::dsp::math::IsFinite(nq) || !protocodus::dsp::math::IsFinite(em))
        {
            nq = 0.0;
            em = emitterAmpsAtCharge(nq, celsius, &cache);
            cache.settled = false;
            charge = nq;
            cache.lastCharge = nq;
            cache.lastEmitter = em;
            cache.lastValid = true;
            outEmitter = em;
            outControl = nq + EvidenceVcaCalibration::inputOhms * em / span_;
            return;
        }
        const auto same = [](double a, double b) noexcept {
            return a == b && (protocodus::dsp::math::BitsOf(a) >> 63) == (protocodus::dsp::math::BitsOf(b) >> 63);
        };
        cache.settled = same(nq, charge);
        if (cache.settled)
        {
            cache.settledCharge = charge; cache.settledTarget = clampedTarget;
            cache.settledSeconds = seconds; cache.settledCelsius = celsius;
            cache.settledSpan = span_;
        }
        charge = nq;
        cache.lastCharge = nq;
        cache.lastEmitter = em;
        cache.lastValid = true;
        outEmitter = em;
        outControl = nq + EvidenceVcaCalibration::inputOhms * em / span_;
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE protocodus::dsp::math::Double2 evalOmegaPair(
        protocodus::dsp::math::Double2 v, CurrentCache& cache0, CurrentCache& cache1) const noexcept
    {
        using Double2 = protocodus::dsp::math::Double2;
        if (cache0.lastHighV > omegaMax && cache1.lastHighV > omegaMax)
        {
            const Double2 d = v - Double2::Of(cache0.lastHighV, cache1.lastHighV);
            if (!protocodus::dsp::math::AnyMagBitsExceed(d, 0x3fd0000000000000ull))
            {
                const Double2 w = Double2::Of(cache0.lastHighW, cache1.lastHighW);
                const Double2 d1 = Double2::Of(cache0.lastHighD1, cache1.lastHighD1);
                const Double2 d2 = Double2::Of(cache0.lastHighD2, cache1.lastHighD2);
                const Double2 d3 = Double2::Of(cache0.lastHighD3, cache1.lastHighD3);
                return protocodus::dsp::math::MulAdd(w, d,
                    protocodus::dsp::math::MulAdd(d1, d,
                        protocodus::dsp::math::MulAdd(d2, d, d3)));
            }
        }
        const double v0 = v[0];
        const double v1 = v[1];
        if (v0 >= omegaMin && v0 <= omegaMax && v1 >= omegaMin && v1 <= omegaMax)
        {
            const Double2 u = (v - Double2::Splat(omegaMin)) * omegaInvStep;
            const int cell0 = protocodus::dsp::math::Min(static_cast<int>(u[0]), omegaSteps - 1);
            const int cell1 = protocodus::dsp::math::Min(static_cast<int>(u[1]), omegaSteps - 1);
            const Double2 f = u - Double2::Of(static_cast<double>(cell0), static_cast<double>(cell1));
            const Double2 oneMinusF = Double2::Splat(1.0) - f;
            const auto& a0 = omegaTable_[static_cast<std::size_t>(cell0)];
            const auto& b0 = omegaTable_[static_cast<std::size_t>(cell0) + 1u];
            const auto& a1 = omegaTable_[static_cast<std::size_t>(cell1)];
            const auto& b1 = omegaTable_[static_cast<std::size_t>(cell1) + 1u];
            const Double2 av = Double2::Of(a0.value, a1.value);
            const Double2 diff = Double2::Of(b0.value, b1.value) - av;
            const Double2 sa = Double2::Of(a0.scaledSlope, a1.scaledSlope);
            const Double2 sb = Double2::Of(b0.scaledSlope, b1.scaledSlope);
            const Double2 hermite = oneMinusF * sa - f * sb + (2.0 * f - 1.0) * diff;
            return protocodus::dsp::math::MulAdd(av, f, diff)
                + (f * oneMinusF) * hermite;
        }
        return Double2::Of(evalOmega(v0, &cache0), evalOmega(v1, &cache1));
    }
    [[nodiscard]] double advanceUncached(
        double charge, double target, double seconds,
        double celsius, CurrentCache* cache) const noexcept
    {
        int steps = 1;
        if (charge < .08 && target > charge)
        {
            const double thermal = EvidenceVcaCalibration::thermalVolts
                * ((protocodus::dsp::math::Clamp(celsius, 25.0, 64.0) + 273.15) / 298.15);
            if (seconds * (target - charge)
                    / (EvidenceVcaCalibration::inputOhms * capacitanceFarads)
                        > .5 * thermal / span_)
                steps = 8;
        }
        return advanceDriven(charge, seconds, celsius,
            [target](double) noexcept { return target; }, steps, cache);
    }
    struct ThermalMapping
    {
        double vtOverR {};
        double vSlope {};
        double vOffset {};
    };
    [[nodiscard]] ThermalMapping mappingFor(double celsius, double resistance) const noexcept
    {
        const double safeCelsius = protocodus::dsp::math::IsFinite(celsius) ? celsius : 25.0;
        const double clampedCelsius = protocodus::dsp::math::Clamp(safeCelsius,
            static_cast<double>(minimumCelsius), static_cast<double>(maximumCelsius));
        const double thermal = EvidenceVcaCalibration::thermalVolts
            * ((clampedCelsius + 273.15) / 298.15);
        const double vbe = EvidenceVcaCalibration::referenceVbe
            + EvidenceVcaCalibration::referenceVbeVoltsPerCelsius * (clampedCelsius - 25.0);
        constexpr double emitterReference = EvidenceVcaCalibration::referenceCollectorAmps
            * (1.0 + 1.0 / EvidenceVcaCalibration::beta);
        const double logIs = protocodus::dsp::math::Log(emitterReference) - vbe / thermal;
        const double invThermal = 1.0 / thermal;
        return {
            thermal / resistance,
            span_ * invThermal,
            EvidenceVcaCalibration::standoffVolts * invThermal
                + protocodus::dsp::math::Log(resistance * invThermal) + logIs
        };
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double evalDerivative(
        double q, double target, double vtOverR,
        double vSlope, double vOffset, CurrentCache* cache) const noexcept
    {
        // The four RK stages are one serial chain. Multiplying by this fixed
        // reciprocal instead of dividing by the RC product keeps divider
        // latency off that chain; the results differ only in final-bit
        // rounding, about 1e-16 of the charge.
        constexpr double inverseInputTime =
            1.0 / (EvidenceVcaCalibration::inputOhms * capacitanceFarads);
        const double safeQ = protocodus::dsp::math::IsFinite(q) ? q : 0.0;
        const double clampedQ = protocodus::dsp::math::Clamp(safeQ, minimumCharge, maximumCharge);
        const double safeTarget = protocodus::dsp::math::IsFinite(target)
            ? protocodus::dsp::math::Clamp(target, 0.0, 1.0) : 0.0;
        const double emitterAmps = vtOverR * evalOmega(vOffset + vSlope * clampedQ, cache);
        return (safeTarget - safeQ) * inverseInputTime
            - emitterAmps * inverseSpanCapacitance_;
    }
    [[nodiscard]] static double asymptoticOmega(double v, double logV) noexcept
    {
        const double lOverV = logV / v;
        const double y0 = v - logV + lOverV;
        const double t = (logV - lOverV) / v;
        const double t2 = t * t;
        const double t4 = t2 * t2;
        const double p01 = 1.0 + 0.5 * t;
        const double p23 = (1.0 / 3.0) + 0.25 * t;
        const double p45 = 0.2 + (1.0 / 6.0) * t;
        const double p67 = (1.0 / 7.0) + 0.125 * t;
        const double ln1mt = -t * ((p01 + t2 * p23) + t4 * (p45 + t2 * p67));
        const double res = (y0 - v) + logV + ln1mt;
        return y0 - res * (y0 / (y0 + 1.0));
    }
    [[nodiscard]] YOUKNOW_VCA_NOINLINE double evalLogHighMiss(
        double v, CurrentCache* cache) const noexcept
    {
        const double w = asymptoticOmega(v, protocodus::dsp::math::Log(v));
        if (cache)
        {
            const double u = 1.0 / (1.0 + w);
            const double d1 = w * u;
            const double u2 = u * u;
            cache->lastHighV = v;
            cache->lastHighW = w;
            cache->lastHighD1 = d1;
            cache->lastHighD2 = 0.5 * d1 * u2;
            cache->lastHighD3 = (1.0 / 6.0) * d1 * (1.0 - 2.0 * w) * (u2 * u2);
        }
        return w;
    }
    [[nodiscard]] YOUKNOW_VCA_NOINLINE double evalOmegaLowOrFallback(
        double v, CurrentCache* cache) const noexcept
    {
        if (v < omegaMin && v >= -745.0)
        {
            if (v < -709.0)
                return 0.0;
            double e = 0.0;
            if (cache && cache->lastLowV < omegaMin && cache->lastLowV >= -708.0
                && protocodus::dsp::math::Abs(v - cache->lastLowV) <= 0.05)
            {
                const double d = v - cache->lastLowV;
                e = cache->lastLowExpV * (1.0 + d * (1.0 + d * (0.5 + d * ((1.0 / 6.0)
                    + d * ((1.0 / 24.0) + d * ((1.0 / 120.0) + d * ((1.0 / 720.0)
                    + d * ((1.0 / 5040.0) + d * (1.0 / 40320.0)))))))));
            }
            else
            {
                e = protocodus::dsp::math::Exp(v);
                if (cache)
                {
                    cache->lastLowV = v;
                    cache->lastLowExpV = e;
                }
            }
            if (e == 0.0)
                return 0.0;
            return e * (1.0 - e * (1.0 - 1.5 * e));
        }
        return wrightOmega(v);
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double evalOmega(
        double v, CurrentCache* cache = nullptr) const noexcept
    {
        if (v >= omegaMin && v <= omegaMax)
        {
            const double u = (v - omegaMin) * omegaInvStep;
            const int cell = protocodus::dsp::math::Min(static_cast<int>(u), omegaSteps - 1);
            const auto index = static_cast<std::size_t>(cell);
            const double f = u - static_cast<double>(cell);
            const double oneMinusF = 1.0 - f;
            const auto& a = omegaTable_[index];
            const auto& b = omegaTable_[index + 1u];
            const double diff = b.value - a.value;
            return a.value + f * diff
                + (f * oneMinusF) * (oneMinusF * a.scaledSlope - f * b.scaledSlope + (2.0 * f - 1.0) * diff);
        }
        if (v > omegaMax && v < 1.0e100)
        {
            if (cache && cache->lastHighV > omegaMax
                && protocodus::dsp::math::Abs(v - cache->lastHighV) <= 0.25)
            {
                const double d = v - cache->lastHighV;
                return cache->lastHighW + d * (cache->lastHighD1
                    + d * (cache->lastHighD2 + d * cache->lastHighD3));
            }
            return evalLogHighMiss(v, cache);
        }
        return evalOmegaLowOrFallback(v, cache);
    }
    YOUKNOW_VCA_ALWAYS_INLINE void ensureMapping(double celsius, CurrentCache& cache) const noexcept
    {
        if (!cache.valid || cache.celsius != celsius || cache.span != span_)
        {
            const auto mapping = mappingFor(celsius, EvidenceVcaCalibration::emitterOhms);
            cache.vtOverR = mapping.vtOverR;
            cache.vSlope = mapping.vSlope;
            cache.vOffset = mapping.vOffset;
            cache.celsius = celsius;
            cache.span = span_;
            cache.valid = true;
            cache.lastValid = false;
        }
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double sampleCached(double charge, double celsius,
                                                                CurrentCache& cache) const noexcept
    {
        const double safeCharge = protocodus::dsp::math::IsFinite(charge) ? charge : 0.0;
        const double safeCelsius = protocodus::dsp::math::IsFinite(celsius) ? celsius : 25.0;
        if (cache.lastValid && cache.lastCharge == safeCharge && cache.celsius == safeCelsius && cache.span == span_)
            return cache.lastEmitter;
        ensureMapping(safeCelsius, cache);
        const double clamped = protocodus::dsp::math::Clamp(safeCharge, minimumCharge, maximumCharge);
        const double result = cache.vtOverR * evalOmega(cache.vOffset + cache.vSlope * clamped, &cache);
        cache.lastCharge = safeCharge;
        cache.lastEmitter = result;
        cache.lastValid = true;
        return result;
    }
    [[nodiscard]] double sample(double coordinate, double celsius, bool capacitor) const noexcept
    {
        const double safeCoord = protocodus::dsp::math::IsFinite(coordinate) ? coordinate : 0.0;
        const double safeCelsius = protocodus::dsp::math::IsFinite(celsius) ? celsius : 25.0;
        const double clamped = capacitor
            ? protocodus::dsp::math::Clamp(safeCoord, minimumCharge, maximumCharge)
            : protocodus::dsp::math::Clamp(safeCoord, 0.0, 1.0);
        const double resistance = capacitor
            ? EvidenceVcaCalibration::emitterOhms
            : (EvidenceVcaCalibration::inputOhms + EvidenceVcaCalibration::emitterOhms);
        const auto mapping = mappingFor(safeCelsius, resistance);
        return mapping.vtOverR * evalOmega(mapping.vOffset + mapping.vSlope * clamped);
    }
    double span_;
    double inverseSpanCapacitance_;
    std::array<OmegaNode, omegaSteps + 1> omegaTable_ {};
};
} // namespace youknow

#undef YOUKNOW_VCA_ALWAYS_INLINE
#undef YOUKNOW_VCA_NOINLINE
