#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/LinearAlgebra.h"
#include "YouKnowFinite.h"
#include <array>

namespace youknow
{
// Comparison circuit for IC3 and the complete C14/HPF passive network.
// Roland Service Notes p.15: C14=10uF, R39=33k; C11=4.7nF,
// C10=15nF, R21/R23=1M, R25..R29=47k; C9=47nF, C8=10nF,
// R22=47k, R18=100k, R19=10k, C6=22nF and R24=220k.
// https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf
//
// Toshiba TC4052BP's current data gives 240/110/80 ohms typical at
// 5/10/15V total supply, 25C; those are comparison coordinates, not an
// installed-part measurement. The Juno uses +5V and the Tr3 negative rail,
// not +/-7.5V. R13 is 4.7K and R14 10K on p.15, dividing ground against the
// -15V rail, so Tr3's base sits at -15 * 10/14.7 = -10.2V; its emitter rail
// depends on the junction. This read -2.63V until 2026-09-11, which is what
// the same divider returns if R13 is misread as 47K; the printed value is
// 4.7K on p.15 and on the HS-60's drawing of the same network. Nothing
// computed here ever used the figure -- so only the description was wrong.
// Therefore this API requires an explicit resistance and never silently
// installs one of the published supply points as the Juno's.
// https://toshiba.semicon-storage.com/info/TC4052BP_datasheet_en_20160115.pdf?did=18603&prodName=TC4052BP
// Charge injection, voltage-dependent Ron, leakage and rail clipping are
// deliberately uncalibrated. All deselected capacitor stores remain live.
// The current sheet's p.5 bounds IOFF at +/-100 nA (25C, 18V test), not
// an installed leakage waveform. It gives typical 10 pF switch-input,
// 30 pF TC4052 output and 0.2 pF feedthrough capacitance (last two at 10V).
// Feedthrough capacitance is not a switching charge-injection specification;
// neither it nor the absolute-maximum voltages defines a rail-clipping law.
class HighPassSwitchCircuit
{
public:
    static constexpr int stores = 5;
    using State = std::array<double, stores>;

    void prepare(double rate, double resistance) noexcept
    {
        // Only setup builds/inverts matrices; no allocation or inversion in
        // process(). Retain the physical capacitor voltages on rate changes.
        if (!finiteValue(rate) || !(rate > 0.0)
            || !finiteValue(resistance) || !(resistance > 0.0))
        {
            intervalSeconds_ = 0.0;
            switchWindowSeconds_ = 0.0;
            switchRemainingSeconds_ = 0.0;
            switchSteps_ = 1;
            ordinary_ = {};
            switching_ = {};
            return;
        }
        const double fastTau = resistance * (47e-9 * 10e-9 / (47e-9 + 10e-9));
        intervalSeconds_ = 1.0 / rate;
        switchWindowSeconds_ = 10.0 * fastTau;
        const double rawSteps = (fastTau > 0.0) ? (10.0 / (rate * fastTau)) : 4096.0;
        const double clampedSteps = finiteValue(rawSteps)
            ? protocodus::dsp::math::Clamp(rawSteps, 1.0, 4096.0)
            : 4096.0;
        switchSteps_ = protocodus::dsp::math::Clamp(
            static_cast<int>(protocodus::dsp::math::Ceil(clampedSteps)), 1, 4096);
        for (std::size_t mode = 0; mode != 4; ++mode)
        {
            ordinary_[mode] = makeKernel(mode, resistance, 1.0 / rate);
            switching_[mode] = makeKernel(mode, resistance, 1.0 / (rate * switchSteps_));
        }
    }

    void reset() noexcept
    {
        voltage_.fill(0); feedbackVoltage_ = 0; previousMode_ = -1;
        switchRemainingSeconds_ = 0;
    }

    // Boost's IC4b feedback R18 over R19 and its R24 return into IC4a, as
    // installed. The kernels hold the printed 100k / 10k / 220k; these only
    // rescale C6's two currents and the return, so no matrix is rebuilt.
    // The nominal parts restore the printed circuit bit for bit.
    void setBoostResistors(double feedbackOhms, double groundOhms,
                           double returnOhms) noexcept
    {
        if (!finiteValue(feedbackOhms) || !(feedbackOhms > 0.0)
            || !finiteValue(groundOhms) || !(groundOhms > 0.0)
            || !finiteValue(returnOhms) || !(returnOhms > 0.0))
            return;
        leakScale_ = 100e3 / feedbackOhms;
        driveScale_ = 10e3 / groundOhms;
        returnGain_ = 47e3 / returnOhms;
    }

    template <typename Clip>
    double process(double input, int mode, Clip clip) noexcept
    {
        mode = protocodus::dsp::math::Clamp(mode, 0, 3); // panel order: Boost, One, Two, Three
        double output = 0;
        if (mode != previousMode_)
        {
            switchRemainingSeconds_ = switchWindowSeconds_;
            previousMode_ = mode;
        }
        if (switchRemainingSeconds_ > 0)
        {
            // Resolve redistribution for at least ten physical Ron*Cseries
            // time constants. At high internal rates the first sample covers
            // only part of that interval: dropping straight back to the
            // coarse kernel leaves a spurious alternating fast-mode residue.
            // The remaining time survives rate changes; only the final
            // internal interval is rounded upward to its sample boundary.
            for (int i = 0; i != switchSteps_; ++i)
                output += step(input, switching_[mode], clip);
            output /= switchSteps_;
            switchRemainingSeconds_ = protocodus::dsp::math::Max(0.0,
                switchRemainingSeconds_ - intervalSeconds_);
        }
        else
            output = step(input, ordinary_[mode], clip);
        if (!finiteValue(output)) { reset(); return 0; }
        return output;
    }

private:
    friend struct HighPassSwitchTestAccess;
    struct Kernel
    {
        std::array<State, stores> transition {};
        State input {}, direct {}, boostNode {};
        double directInput {}, boostInput {}, feedbackLeak {}, feedbackDrive {};
    };
    std::array<Kernel, 4> ordinary_ {}, switching_ {};
    State voltage_ {};
    double feedbackVoltage_ {};
    double leakScale_ {1}, driveScale_ {1}, returnGain_ {47e3 / 220e3};
    double intervalSeconds_ {}, switchWindowSeconds_ {}, switchRemainingSeconds_ {};
    int previousMode_ {-1}, switchSteps_ {1};

    static Kernel makeKernel(std::size_t mode, double ron, double h) noexcept
    {
        if (!finiteValue(ron) || !(ron > 0.0) || !finiteValue(h) || !(h > 0.0) || mode >= 4)
            return {};
        // Midpoint nodes: common, Y0, C11-right, Y1, C10-right, Y2, Y3, N.
        // Each capacitor carries its physical start-of-interval voltage.
        // Midpoint I = 2C/h * (Vmid - Vstart); Vnext = 2Vmid - Vstart.
        constexpr std::size_t nodes = 8, rhsColumns = stores + 1;
        std::array<std::array<double, nodes>, nodes> matrix {};
        std::array<std::array<double, rhsColumns>, nodes> rhs {};
        const auto resistor = [&](std::size_t p, int q, double r) {
            const double g = 1.0 / r;
            matrix[p][p] += g;
            if (q >= 0)
            {
                const auto qu = static_cast<std::size_t>(q);
                matrix[qu][qu] += g; matrix[p][qu] -= g; matrix[qu][p] -= g;
            }
        };
        resistor(0, -1, 33000);
        resistor(1, -1, 1e6); resistor(3, -1, 1e6);
        for (std::size_t node : {2u, 4u, 5u, 6u}) resistor(node, -1, 47000);
        resistor(6, 7, 47000);
        constexpr std::array<int, 4> selected {6, 5, 3, 1};
        resistor(0, selected[mode], ron);
        // p=-2 denotes the driven source, q=-1 denotes ground.
        constexpr std::array<int, stores> p {-2, 1, 3, 6, 7}, q {0, 2, 4, 7, -1};
        constexpr State capacitance {10e-6, 4.7e-9, 15e-9, 47e-9, 10e-9};
        for (std::size_t c = 0; c != stores; ++c)
        {
            const double g = 2.0 * capacitance[c] / h;
            if (p[c] >= 0)
            {
                const auto pu = static_cast<std::size_t>(p[c]);
                matrix[pu][pu] += g; rhs[pu][c] += g;
                if (q[c] >= 0) matrix[pu][static_cast<std::size_t>(q[c])] -= g;
            }
            if (q[c] >= 0)
            {
                const auto qu = static_cast<std::size_t>(q[c]);
                matrix[qu][qu] += g; rhs[qu][c] -= g;
                if (p[c] >= 0) matrix[qu][static_cast<std::size_t>(p[c])] -= g;
                else if (p[c] == -2) rhs[qu][stores] += g;
            }
        }
        std::array<std::array<double, nodes>, nodes> inverse {};
        if (!protocodus::dsp::math::Inverse<double, nodes>(matrix, inverse))
            return {};
        std::array<std::array<double, rhsColumns>, nodes> solved {};
        for (std::size_t row = 0; row != nodes; ++row)
            for (std::size_t v = 0; v != rhsColumns; ++v)
            {
                double sum = 0.0;
                for (std::size_t col = 0; col != nodes; ++col)
                    sum += inverse[row][col] * rhs[col][v];
                if (!finiteValue(sum))
                    return {};
                solved[row][v] = sum;
            }
        Kernel k;
        for (std::size_t c = 0; c != stores; ++c)
            for (std::size_t v = 0; v != stores + 1; ++v)
            {
                double mid = 0;
                if (p[c] >= 0) mid += solved[static_cast<std::size_t>(p[c])][v];
                else if (p[c] == -2 && v == stores) mid += 1;
                if (q[c] >= 0) mid -= solved[static_cast<std::size_t>(q[c])][v];
                if (v == stores) k.input[c] = 2 * mid;
                else k.transition[c][v] = 2 * mid - (c == v ? 1 : 0);
            }
        for (std::size_t v = 0; v != stores + 1; ++v)
        {
            double direct = 0;
            for (std::size_t node : {2u, 4u, 5u, 6u}) direct += solved[node][v];
            if (v == stores) { k.directInput = direct; k.boostInput = solved[7][v]; }
            else { k.direct[v] = direct; k.boostNode[v] = solved[7][v]; }
        }
        k.feedbackLeak = h / (2 * 100e3 * 22e-9);
        k.feedbackDrive = h / (2 * 10e3 * 22e-9);
        return k;
    }

    template <typename Clip>
    double step(double input, const Kernel& k, Clip clip) noexcept
    {
        double direct = k.directInput * input, n = k.boostInput * input;
        State next {};
        for (std::size_t i = 0; i != stores; ++i)
        {
            direct += k.direct[i] * voltage_[i]; n += k.boostNode[i] * voltage_[i];
            next[i] = k.input[i] * input;
            for (std::size_t j = 0; j != stores; ++j) next[i] += k.transition[i][j] * voltage_[j];
        }
        const double leak = k.feedbackLeak * leakScale_, drive = k.feedbackDrive * driveScale_;
        double c6 = (feedbackVoltage_ + drive * n) / (1 + leak);
        double out = clip(n + c6);
        if (protocodus::dsp::math::Abs(out - n - c6) > 1e-6 * protocodus::dsp::math::Max(1.0, protocodus::dsp::math::Abs(n + c6)))
        {
            // Include the feedback capacitor's changed current when IC4b
            // approaches the existing amplifier swing policy. This fixed
            // point is contractive (ratio <.23 at the minimum 8kHz rate).
            for (int i = 0; i != 12; ++i)
                c6 = (feedbackVoltage_ + drive * clip(n + c6))
                   / (1 + leak + drive);
            out = clip(n + c6);
        }
        feedbackVoltage_ = protocodus::dsp::math::FlushTiny(2 * c6 - feedbackVoltage_);
        for (std::size_t i = 0; i != stores; ++i)
            voltage_[i] = protocodus::dsp::math::FlushTiny(next[i]);
        return direct + returnGain_ * out;
    }
};
} // namespace youknow
