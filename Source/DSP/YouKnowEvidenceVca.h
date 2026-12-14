#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <array>

// advance() sits on every voice slot's interval path. Its settled check must
// not cost it the inlining the bare integrator gets.
#if defined(_MSC_VER)
#define YOUKNOW_VCA_ALWAYS_INLINE __forceinline
#elif defined(__clang__) || defined(__GNUC__)
#define YOUKNOW_VCA_ALWAYS_INLINE __attribute__((always_inline))
#else
#define YOUKNOW_VCA_ALWAYS_INLINE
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
        const double supply = standoffVolts + protocodus::dsp::math::Clamp(control, 0.0, 1.0) * span_;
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
        return gain_[index] + static_cast<float>(position - index) * (gain_[index + 1] - gain_[index]);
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
    struct CurrentCache
    {
        double celsius {}, span {}, first {}, difference {};
        // The cell's left edge as a double: the same value as the cell
        // number sampleCached computes, read from here on a hit.
        double cellPosition {};
        std::size_t index {};
        bool valid {};
        // advance() is a pure function of its inputs and the circuit. When an
        // interval returns its own starting charge (a settled card at a held
        // target), the next interval with the same inputs would too.
        double settledCharge {}, settledTarget {}, settledSeconds {}, settledCelsius {},
            settledSpan {};
        bool settled {};
        double lastCharge {}, lastEmitter {};
        bool lastValid {};
        double tempCelsius {}, tempFraction {}, tempOneMinusFraction {}, tempWeight {}, tempTwoFMinus1 {};
        std::size_t tempLow {};
        bool tempValid {};
    };

private:
    struct Row
    {
        std::array<double, tableSteps + 1> capacitor {};
        std::array<double, tableSteps + 1> control {};
        std::array<float, tableSteps + 1> capacitorTemperatureSlope {};
        std::array<float, tableSteps + 1> controlTemperatureSlope {};
    };
public:

    constexpr VcaJunctionTemperatureCircuit(double span,
        const std::array<Row, maximumCelsius - minimumCelsius + 1>& rows) noexcept
        : span_(span), inverseSpanCapacitance_(1.0 / (span * capacitanceFarads)), rows_(rows)
    {
    }

    explicit VcaJunctionTemperatureCircuit(double span) noexcept
        : span_(span), inverseSpanCapacitance_(1.0 / (span * capacitanceFarads))
    {
        const double emitterReference = EvidenceVcaCalibration::referenceCollectorAmps
            * (1 + 1 / EvidenceVcaCalibration::beta);
        for (int temperature = minimumCelsius; temperature <= maximumCelsius; ++temperature)
        {
            auto& row = rows_[static_cast<std::size_t>(temperature - minimumCelsius)];
            const double thermal = EvidenceVcaCalibration::thermalVolts
                * ((temperature + 273.15) / 298.15);
            const double vbe = EvidenceVcaCalibration::referenceVbe
                + EvidenceVcaCalibration::referenceVbeVoltsPerCelsius * (temperature - 25);
            const double logIs = protocodus::dsp::math::Log(emitterReference) - vbe / thermal;
            for (int index = 0; index <= tableSteps; ++index)
            {
                const double control = static_cast<double>(index) / tableSteps;
                const double charge = minimumCharge + control * (maximumCharge - minimumCharge);
                row.capacitor[static_cast<std::size_t>(index)] = solveEmitter(
                    EvidenceVcaCalibration::standoffVolts + span * charge,
                    EvidenceVcaCalibration::emitterOhms, thermal, logIs);
                row.control[static_cast<std::size_t>(index)] = solveEmitter(
                    EvidenceVcaCalibration::standoffVolts + span * control,
                    EvidenceVcaCalibration::inputOhms + EvidenceVcaCalibration::emitterOhms,
                    thermal, logIs);
                // Implicit differentiation at fixed applied voltage:
                // dIe/dT = -(dVbe_ref/dT + dVt/dT*log(Ie/Ie_ref))
                //          /(R + Vt/Ie). Float storage affects this small
                // interpolation correction, not the retained current table.
                const auto derivative = [&](double current, double resistance) noexcept {
                    return static_cast<float>(-(EvidenceVcaCalibration::referenceVbeVoltsPerCelsius
                        + EvidenceVcaCalibration::thermalVolts / 298.15
                            * protocodus::dsp::math::Log(current / emitterReference))
                        / (resistance + thermal / current));
                };
                row.capacitorTemperatureSlope[static_cast<std::size_t>(index)] = derivative(
                    row.capacitor[static_cast<std::size_t>(index)], EvidenceVcaCalibration::emitterOhms);
                row.controlTemperatureSlope[static_cast<std::size_t>(index)] = derivative(
                    row.control[static_cast<std::size_t>(index)],
                    EvidenceVcaCalibration::inputOhms + EvidenceVcaCalibration::emitterOhms);
            }
        }
    }
    [[nodiscard]] double emitterAmpsAtCharge(double charge, double celsius,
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
    [[nodiscard]] double controlAtCharge(double charge, double celsius,
                                         CurrentCache* cache = nullptr) const noexcept
    {
        return charge + EvidenceVcaCalibration::inputOhms
            * emitterAmpsAtCharge(charge, celsius, cache) / span_;
    }
    template<class Drive>
    [[nodiscard]] double advanceDriven(double charge, double seconds, double celsius,
                                        const Drive& drive, int steps,
                                        CurrentCache* cache = nullptr) const noexcept
    {
        if (!(seconds > 0.0)) return charge;
        const int stepCount = protocodus::dsp::math::Max(steps, 1);
        const double dt = stepCount == 1 ? seconds : seconds / stepCount;
        // The four RK stages are one serial chain. Multiplying by these fixed
        // reciprocals instead of dividing by the RC products keeps divider
        // latency off that chain; the results differ only in final-bit
        // rounding, about 1e-16 of the charge.
        constexpr double inverseInputTime =
            1.0 / (EvidenceVcaCalibration::inputOhms * capacitanceFarads);
        const auto derivative = [&](double q, double target) noexcept {
            return (protocodus::dsp::math::Clamp(target, 0.0, 1.0) - q) * inverseInputTime
                - emitterAmpsAtCharge(q, celsius, cache) * inverseSpanCapacitance_;
        };
        for (int step = 0; step < stepCount; ++step)
        {
            const double t = step * dt;
            const double a = derivative(charge, drive(t));
            const double b = derivative(charge + .5 * dt * a, drive(t + .5 * dt));
            const double c = derivative(charge + .5 * dt * b, drive(t + .5 * dt));
            const double d = derivative(charge + dt * c, drive(t + dt));
            charge = protocodus::dsp::math::Clamp(charge + dt * (a + 2*b + 2*c + d) * (1.0 / 6.0),
                                minimumCharge, maximumCharge);
        }
        return charge;
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double advance(double charge, double target, double seconds,
                                 double celsius, CurrentCache* cache = nullptr) const noexcept
    {
        const auto same = [](double a, double b) noexcept {
            return a == b && (protocodus::dsp::math::BitsOf(a) >> 63) == (protocodus::dsp::math::BitsOf(b) >> 63);
        };
        if (cache && cache->settled && same(charge, cache->settledCharge)
            && same(target, cache->settledTarget) && same(seconds, cache->settledSeconds)
            && same(celsius, cache->settledCelsius) && cache->settledSpan == span_)
            return charge;
        const double result = advanceUncached(charge, target, seconds, celsius, cache);
        if (cache)
        {
            // Recorded only at a fixed point, so a card that is still moving
            // pays one comparison here and nothing more.
            cache->settled = same(result, charge);
            if (cache->settled)
            {
                cache->settledCharge = charge; cache->settledTarget = target;
                cache->settledSeconds = seconds; cache->settledCelsius = celsius;
                cache->settledSpan = span_;
            }
        }
        return result;
    }
private:
    [[nodiscard]] double advanceUncached(double charge, double target, double seconds,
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
    static double solveEmitter(double supply, double series, double thermal, double logIs) noexcept
    {
        double logarithm = protocodus::dsp::math::Log(protocodus::dsp::math::Max(supply / series, 1e-30));
        for (int iteration = 0; iteration < 24; ++iteration)
        {
            const double current = protocodus::dsp::math::Exp(logarithm);
            const double step = (series * current + thermal * (logarithm - logIs) - supply)
                / (series * current + thermal);
            logarithm -= step;
            if (protocodus::dsp::math::Abs(step) < 1e-14) break;
        }
        return protocodus::dsp::math::Exp(logarithm);
    }
    [[nodiscard]] YOUKNOW_VCA_ALWAYS_INLINE double sampleCached(double charge, double celsius,
                                                                CurrentCache& cache) const noexcept
    {
        if (cache.lastValid && cache.lastCharge == charge && cache.celsius == celsius && cache.span == span_)
            return cache.lastEmitter;
        constexpr double inverseChargeSpan = 1.0 / (maximumCharge - minimumCharge);
        const double normalized = (charge - minimumCharge) * inverseChargeSpan;
        const double position = protocodus::dsp::math::Clamp(normalized, 0.0, 1.0) * tableSteps;
        // Convert the cell through int, not size_t: the same value, without the
        // unsigned-to-double sequence on the RK stages' serial chain.
        const int cell = protocodus::dsp::math::Min(static_cast<int>(position), tableSteps - 1);
        const auto index = static_cast<std::size_t>(cell);
        if (!cache.valid || cache.index != index || cache.celsius != celsius || cache.span != span_)
            refreshCache(index, celsius, cache);
        // Temperature interpolation and charge interpolation commute. Cache
        // only the two knots of the current cell, preserving all 8192 cells,
        // every RK4 evaluation and the exact temperature. This reassociation
        // changes double rounding only; no control is quantized or held.
        // The fraction reads the cached cell edge, so on the RK stages' serial
        // chain the int round trip above only feeds the (predicted) check.
        const double result = cache.first + (position - cache.cellPosition) * cache.difference;
        cache.lastCharge = charge;
        cache.lastEmitter = result;
        cache.lastValid = true;
        return result;
    }
    void refreshCache(std::size_t index, double celsius, CurrentCache& cache) const noexcept
    {
        if (!cache.tempValid || cache.tempCelsius != celsius)
        {
            const double temperature = protocodus::dsp::math::Clamp(celsius,
                static_cast<double>(minimumCelsius), static_cast<double>(maximumCelsius)) - minimumCelsius;
            const auto low = static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(temperature),
                maximumCelsius - minimumCelsius - 1));
            const double fraction = temperature - low;
            cache.tempCelsius = celsius;
            cache.tempLow = low;
            cache.tempFraction = fraction;
            cache.tempOneMinusFraction = 1.0 - fraction;
            cache.tempWeight = fraction * cache.tempOneMinusFraction;
            cache.tempTwoFMinus1 = 2.0 * fraction - 1.0;
            cache.tempValid = true;
        }
        const auto low = cache.tempLow;
        const double fraction = cache.tempFraction;
        const double oneMinusFraction = cache.tempOneMinusFraction;
        const double weight = cache.tempWeight;
        const double twoFMinus1 = cache.tempTwoFMinus1;
        const auto knot = [&](std::size_t at) {
            const double first = rows_[low].capacitor[at];
            const double difference = rows_[low+1].capacitor[at] - first;
            return first + fraction * difference + weight
                * (oneMinusFraction * rows_[low].capacitorTemperatureSlope[at]
                    - fraction * rows_[low+1].capacitorTemperatureSlope[at]
                    + twoFMinus1 * difference);
        };
        const double first = knot(index);
        cache.celsius = celsius; cache.span = span_; cache.first = first;
        cache.difference = knot(index+1)-first; cache.index = index; cache.valid = true;
        cache.cellPosition = static_cast<double>(index);
        cache.lastValid = false;
    }
    [[nodiscard]] double sample(double coordinate, double celsius, bool capacitor) const noexcept
    {
        const double temperature = protocodus::dsp::math::Clamp(celsius,
            static_cast<double>(minimumCelsius), static_cast<double>(maximumCelsius)) - minimumCelsius;
        const auto low = static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(temperature),
            maximumCelsius - minimumCelsius - 1));
        const double fraction = temperature - low;
        const double normalized = capacitor
            ? (coordinate - minimumCharge) / (maximumCharge - minimumCharge) : coordinate;
        const double position = protocodus::dsp::math::Clamp(normalized, 0.0, 1.0) * tableSteps;
        const auto index = static_cast<std::size_t>(protocodus::dsp::math::Min(static_cast<int>(position), tableSteps - 1));
        const auto at = [&](const Row& row) noexcept {
            const auto& values = capacitor ? row.capacitor : row.control;
            return values[index] + (position - index) * (values[index + 1] - values[index]);
        };
        const auto slopeAt = [&](const Row& row) noexcept {
            const auto& values = capacitor ? row.capacitorTemperatureSlope : row.controlTemperatureSlope;
            return static_cast<double>(values[index]) + (position - index)
                * (static_cast<double>(values[index + 1]) - values[index]);
        };
        const double first = at(rows_[low]);
        const double difference = at(rows_[low + 1]) - first;
        return first + fraction * difference + fraction * (1-fraction)
            * ((1-fraction) * slopeAt(rows_[low]) - fraction * slopeAt(rows_[low+1])
                + (2*fraction-1) * difference);
    }
    double span_;
    double inverseSpanCapacitance_;
    std::array<Row, maximumCelsius - minimumCelsius + 1> rows_ {};
};
} // namespace youknow

#undef YOUKNOW_VCA_ALWAYS_INLINE
