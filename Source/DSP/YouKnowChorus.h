#pragma once

#include "YouKnowChorusMuteDrive.h"
#include "YouKnowChorusBucketNoise.h"

#include "ProtocodusDSP/Filters/TptStateVariable.h"
#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/FastMath.h"

#include <array>
#include <cstdint>

namespace youknow
{

// Generalized algebraic soft clip: exactly linear as the normalised magnitude
// approaches zero and bending only as it approaches 1. The engine's VCF
// saturation uses this denominator directly, and the output summer's fixed
// exponent-eight specialization uses equivalent multiplies and roots. The BBD
// write uses the constrained quadratic variant documented in Chorus.cpp.
// This file already builds standalone, so the shared two-term primitive sits
// here.
// Evaluated in double so an extreme finite float still approaches the bound
// instead of overflowing an intermediate power and folding back to zero.
[[nodiscard]] inline double algebraicSoftClipDenominator(
    double normalisedMagnitude, double exponent) noexcept
{
    if (!(normalisedMagnitude > 0.0) || !(exponent > 0.0))
        return 1.0;
    if (normalisedMagnitude >= 1.0e-15)
    {
        if (normalisedMagnitude > 1.0
            && exponent * protocodus::dsp::math::Log(normalisedMagnitude) > 40.0)
            return normalisedMagnitude;
        return protocodus::dsp::math::PowFast(
            1.0 + protocodus::dsp::math::PowFast(normalisedMagnitude, exponent),
            1.0 / exponent);
    }
    return protocodus::dsp::math::Pow(
        1.0 + protocodus::dsp::math::Pow(normalisedMagnitude, exponent),
        1.0 / exponent);
}

// Panel state of the chorus selection.
//
// The original instrument's owner manual and recovered control path describe
// one enable bit plus one binary I/II bit, not a third analogue clock setting.
// Keep the user-requested both-button combination as a fourth product state;
// `settingsFor()` documents this extension's compatibility policy. Roland's
// original owner manual explicitly disallows simultaneous I and II, also
// confirmed by its Boutique developers when describing the JU-06 extension:
// https://www.roland.com/au/promos/roland_boutique/interview_1/
enum class ChorusMode { Off, One, Two, OneTwo };

// Which Mode I timing coordinates the chorus runs on (OwnerBlend: Mode II's too).
//
// Shipping is the engine default, the reference configuration every frozen
// fingerprint tests; the product selects HardwareEvidence through the active
// profile. OwnerBlend remains the earlier ProductFidelityProfile selection,
// the owner's by-ear decision of 2026-09-17 between the three candidates
// OQ-01 names (Docs/decisions.md). The candidates' evidence differs: one is
// an effective recording fit, one a clock-click estimate, and one a
// conditional circuit calculation. None establishes original-unit
// population calibration, and the blend is not a measurement of any unit.
//
//   Shipping        The third-party scope measurement of a designator-faithful
//                   clone board: 3.9 ms centre, +/-2.5 ms, at the schematic's
//                   own derived 0.5533 Hz. Below the project's anchoring bar,
//                   which is why the question is open at all.
//   A11Spectral     Effective coordinates fitted to the verified A11 recording
//                   of identified unit #439522, holding out C2/C4.
//   A11ClickTiming  KR-106's clock-click series, a different estimator
//                   whose 16 us straight-line residual is independent of the
//                   spectral fit's assumptions, at #439522's 0.514 Hz rate.
//                   Its 3.30 ms / +/-2.13 ms entered KR-106 on 2026-04-10
//                   (3b4a006) with no unit named, beside Chorus I values
//                   labelled Juno-6, and were not re-attributed when the rate
//                   became "lfrancis J106" on 04-24 (fc5051e): unattributed,
//                   probably Juno-6 sibling data, not a reading of #439522.
//   DerivedNominal  Conditional p. 15 oscillator estimate with nominal C53
//                   and assumed current, junction drops, output saturation
//                   and reset dead time. Not an installed tolerance bound.
//   OwnerBlend      The 1:2:1 mean of Shipping, A11Spectral and
//                   A11ClickTiming -- the identified unit's spectral fit
//                   counted twice -- chosen by ear as a compromise weighted
//                   towards that fit: 3.49 ms centre, +/-2.04 ms, 0.5248 Hz.
//                   The historical profile that also moves Mode II: onto the same
//                   excursion at the derived II/I rate ratio, 0.852 Hz,
//                   chosen by ear on 2026-09-22 (settingsFor).
enum class ChorusTimingProfile
{
    Shipping,
    A11Spectral,
    A11ClickTiming,
    DerivedNominal,
    OwnerBlend,
    // The verified A11 Mode-I rate and centre with the sweep measured over
    // the same unit's factory bank (bankSweep in settingsFor), and Mode II
    // on the same excursion at the schematic II/I rate ratio, which the
    // bank's mode-II patches confirm. One original chorus board's effective
    // recording fit, not an installed chip-delay measurement.
    HardwareEvidence
};

// The Panasonic MN3009's lowest small-signal THD and maximum symmetrical
// input swing occur at different input biases. Roland's service procedure
// selects the latter (10 Vpp at MODULE TP2; JACK VR1/VR2 balance clipping).
// ServicedBiasEstimate starts from the typical THD-Vbias graph's roughly
// 0.46% at -8.3 V / 1 kHz / 0 dBm / 40 kHz, deembedding a declared
// 1.25 mVrms noise prior (midpoint of the THD-Vi-derived 1.1-1.4 mV
// bracket) to estimate about 0.43% harmonic distortion at 0.78 Vrms.
// It is a graph-derived component estimate, not an original-unit measurement;
// the graph measurement bandwidth, harmonic phases and exact THD+N split are
// unidentified. This conditional deembedding avoids assigning the entire
// reading to harmonics while the existing physical noise source also runs.
// The symmetric transfer, unity tangent and existing clipping ceiling remain.
// https://www.ka-electronics.com/images/pdf/Panasonic_BBD.pdf#page=40
// https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=19
// ServicedBiasAsymmetric is a declared component-model candidate adopted by
// owner direction on 2026-12-13 (original #439522 harmonic phase and asymmetry
// remain open under OQ-03/04). It extends ServicedBiasEstimate with the
// MN3009 p-channel enhancement MOSFET source-follower square-law asymmetry at
// Roland p. 19's serviced bias (-8.3 V at TP2, +0.8 V toward pinch-off from
// the -9.1 V minimum-THD point; VDD = -15 V, Vth ~= -2 V, RL = 47 kOhm to 0 V,
// small-signal gain ~0.85, raising gm on negative swings and lowering gm on
// positive swings). This breaks odd symmetry (H2-dominant even distortion)
// while preserving f(0) = 0, f'(0) = 1, strict monotonicity, +/-2.924 V rails,
// and Panasonic's 0.4235-0.4378% (0.78 Vrms) and 2.0-2.5% (2.0 Vrms) THD
// anchors.
enum class ChorusBbdTransferProfile
{
    Legacy,
    ServicedBiasEstimate,
    ServicedBiasAsymmetric
};

// Holters/Parker report that the MN3009 itself amplified by about 2.3 dB
// when measured in their Juno-60 circuit (DAFx-18, printed p.16 / PDF p.6).
// Panasonic specifies -4/typ.0/+4 dB at 40 kHz, 1 kHz, 1.7 Vrms, RL100k.
// The sibling measurement is a same-chip insertion-gain prior, not a
// Juno-106 calibration: measurement frequency, bias and loading are unnamed.
// Apply it to the emerging signal before the external postfilter/followers;
// output-referred BBD noise and separately modeled relative line gain retain
// their own scales. UnityReference preserves the uncalibrated comparison.
// https://www.dafx.de/paper-archive/2018/papers/DAFx2018_paper_12.pdf#page=6
// https://www.experimentalistsanonymous.com/diy/Datasheets/MN3009.pdf#page=2
enum class ChorusBbdInsertionGainProfile { UnityReference, HoltersParkerJuno60Estimate };

// A named component approximation, separate from timing and
// insertion-gain calibration. The raw reference retains ideal followers.
// Nominal2SA1015 is the small-signal model and uses Toshiba's typical beta200/Cob4pF coordinates and
// source-based DC bias; it is not a measurement of an installed instrument.
enum class ChorusSupportProfile
{
    IdealFollowers,
    Nominal2SA1015,
    // Same nominal bias/component network, with forward-active exponential
    // collector and finite base currents. Not a transistor saturation model.
    Nominal2SA1015Nonlinear
};

// The four parameter states map one-to-one to the four button combinations.
[[nodiscard]] constexpr ChorusMode chorusModeFor(bool one, bool two) noexcept
{
    if (one && two)
        return ChorusMode::OneTwo;
    if (two)
        return ChorusMode::Two;
    if (one)
        return ChorusMode::One;
    return ChorusMode::Off;
}

[[nodiscard]] constexpr bool chorusOneEngaged(ChorusMode mode) noexcept
{
    return mode == ChorusMode::One || mode == ChorusMode::OneTwo;
}

[[nodiscard]] constexpr bool chorusTwoEngaged(ChorusMode mode) noexcept
{
    return mode == ChorusMode::Two || mode == ChorusMode::OneTwo;
}

// Two 256-stage bucket-brigade delay lines with anti-phase clock modulation,
// as used by the modelled instrument's stereo chorus. There is deliberately no
// compander: the hiss the line adds is part of the effect's signature, so
// removing it would be a different effect.
//
// Everything here is JUCE-free so the regression suites can drive it directly
// and compare it against an independently integrated reference.
class Chorus
{
public:
    // MN3009-class line: 256 stages, two-phase clocked, so one full delay is
    // stages / (2 * clock), measured at the center of its composite output
    // hold. Input captures and new output holds occur on opposite phases:
    // a captured value begins its hold after 127.5 periods, centered at 128.
    // At the 10 kHz minimum clock that center is the quoted 12.8 ms maximum.
    static constexpr int stages = 256;
    static constexpr int cellPairs = stages / 2;

    // Clock frequencies the modelled analogue front end can reach. The line
    // aliases everything above half the clock, so the model refuses to run it
    // outside the part's rated window.
    static constexpr float minimumClockHz = 10000.0f;
    static constexpr float maximumClockHz = 200000.0f;
    // Lowest host rate the engine accepts. The fastest clock against it is the
    // most input captures a single sample can ever have to consume.
    static constexpr float minimumSampleRate = 8000.0f;
    // The shipping HQ policy targets at least 176.4 kHz internally. At and
    // above that grid every profile retains its physical exact linear circuit.
    // Below it the raw reference retains legacy TPT sections; finite followers
    // use a coupled bilinear solve with component-anchored capacitor prewarps.
    // Exact cubic at low grids increases the measured stationary SGA boundary.
    static constexpr float minimumExactInputSupportRate = 176400.0f;
    static constexpr int maximumShiftsPerSample =
        static_cast<int>(maximumClockHz / minimumSampleRate) + 2;
    // One input capture and one new composite output hold per full period.
    static constexpr int maximumHalfCycleEventsPerSample =
        2 * maximumShiftsPerSample;

    // The output polyBLEP has compact support over two numerical samples. At
    // the declared 200 kHz / 8 kHz extreme that interval can contain 50 BBD
    // output events. Two full-period bounds leave explicit headroom while
    // keeping the reconstruction fixed-size and allocation-free.
    static constexpr int maximumBlepEvents = 2 * maximumShiftsPerSample;
    static_assert(maximumBlepEvents
                      >= static_cast<int>(2.0f * maximumClockHz
                                          / minimumSampleRate) + 1);
    // Future bucket values are knowable only until the write head can catch
    // them. The current support ends well before one 128-cell revolution.
    static_assert(maximumBlepEvents < cellPairs);

    // IC6 is the final inverting dry/wet summer on each output. Its 100 kOhm
    // feedback resistor (R70/R67) sees dry through 47 kOhm (R71/R73, off the
    // shared IC2b bus) and wet through 39 kOhm (R72/R74, from the Tr11/Tr12
    // mute JFETs) -- read at designator level from the Service Notes p. 15
    // scan, agreeing with both sibling-board netlists. The wet leg is the
    // hotter one. An earlier revision carried the mirror of this assignment.
    // Polarity is intentionally omitted because both paths invert together;
    // these magnitudes preserve the analogue drive into the following output
    // and VOLUME stages.
    static constexpr float dryMixGain = 100.0f / 47.0f;
    static constexpr float wetMixGain = 100.0f / 39.0f;
    static constexpr float wetToDryGain = wetMixGain / dryMixGain;
    // Nothing trims IC6, so each output's dry and wet gains are its own
    // three R20J legs as drawn (drawnResistance): the outputs' levels and
    // their dry/wet balances differ by what those parts drew. The dry level
    // is set by the preset trims and the wet level is a normalised policy
    // (OQ-04), so, as for the MN3009 insertion offset, only the relative
    // part is modelled: each pair is split about its geometric mean.
    // Factors on the nominal gains, exactly one at Unit Character zero.
    // Tr11/Tr12 and the C25/C28 loading keep the nominal 39k: a drawn leg
    // moves that corner by under 0.2 Hz.
    struct SummerLegScale
    {
        float dryLeft { 1.0f };
        float wetLeft { 1.0f };
        float dryRight { 1.0f };
        float wetRight { 1.0f };
    };
    [[nodiscard]] static SummerLegScale summerLegScale(float calibration,
                                                       bool spread) noexcept;
    // Explicit plug-in declick policy, not a measured mute-transistor value.
    static constexpr float wetMuteTimeConstantSeconds = 0.005f;

    // One model unit at the BBD node, in volts. This is the engine's
    // `internalVoltsPerUnit` seen from inside the chorus; the engine
    // static_asserts the two equal where it can see both, so the coordinate
    // cannot drift between the two files.
    static constexpr float nodeVoltsPerUnit = 2.6f;

    // ------------------------------------------------------------------
    // Panasonic specifies noise at the MN3009 output under fixed conditions:
    // Ta=25 C, VDD=VCPL=-15 V, VCPH=0 V, VGG=-14 V, RL=100 kOhm. The
    // four-page MN3009 sheet (printed p.43) gives:
    //
    //   Noise            Vno  fcp = 100kHz Weighted by "A" curve   Max 0.2  mVrms
    //   Signal to Noise  S/N  Maximum output voltage to noise volt. Typ 88  dB
    //
    // https://www.experimentalistsanonymous.com/diy/Datasheets/MN3009.pdf
    // The separate Panasonic BBD book, printed p.37, instead gives 150 uVrms
    // MAX under the same stated noise conditions (its bandwidth/swing rows
    // also differ). Neither scan states a revision date or typical noise PSD;
    // preserve that source distinction rather than silently choosing a
    // typical amplitude from either maximum. HISS 100% keeps the established
    // 0.200 mVrms product endpoint, still
    // as an upper limit and still not a measurement after Roland's external
    // tap-sum/reconstruction network.
    //
    // The same sheet's TYPICAL THD-Vi curve does carry a noise figure, by
    // implication, and it is the only typical on record. That curve is
    // U-shaped: 0.62 % at 0.3 Vrms falling to a 0.42 % minimum near 0.75 Vrms
    // and rising to about 2.2 % at 2.0 Vrms. A saturating nonlinearity cannot
    // produce the left arm, so the curve is THD+N and its low-level rise is
    // the noise floor entering the measurement. Subtracting the harmonic floor
    // in power gives 1.37, 1.29 and 1.05 mVrms at 0.3, 0.4 and 0.5 Vrms --
    // consistent across three readings, so roughly 1.1-1.4 mVrms unweighted
    // and wideband at the 40 kHz clock the curve is taken at. That is not in
    // conflict with a 0.2 mVrms A-weighted maximum at 100 kHz once weighting
    // and clock rate are accounted for, and it is derived from a small
    // log-log plot, so it is a bracket for OQ-03 rather than an anchor. It is
    // recorded here because the model separates the write nonlinearity from
    // the line noise, and this is the evidence that separation is right.
    //
    // The curve's right arm confirms both anchors bbdTransferBase is fitted
    // to: 0.3 % typ at 0.78 Vrms from the table, about 2.2 % at 2.0 Vrms here.
    // Insertion loss is Min -4 / Typ 0 / Max +4 dB, a real unit-to-unit spread
    // on wet level the model does not carry.
    // https://www.ka-electronics.com/images/pdf/Panasonic_BBD.pdf
    static constexpr float mn3009OutputNoiseAWeightedMaximumVrms = 0.200e-3f;

    // Session-compatible product policy. The old rationale combined a 1.5 V
    // guaranteed *input* swing with an 88 dB typical *maximum-output* S/N row;
    // those are different measurands and cannot derive a 59.7 uVrms typical
    // noise voltage. Retain the established control position, but do not call
    // it a Panasonic typical endpoint.
    //
    // Installed-unit captures now bound it from below: four hash-pinned
    // April 2026 factory-bank takes of #439522, whose chorus board is
    // original, hold a Mode I idle floor well above this position's against
    // the same patch's notes (Tools/AnalyzeChorusIdleFloors.py). The owner
    // chose a level-only match by ear (2026-09-22). The product applies it
    // as ChorusNoiseCalibrationProfile, which carries the measurement, so
    // this control position and its sessions keep their meaning. The
    // captured hiss is also brighter; no mechanism for that is modelled
    // (OQ-03).
    static constexpr float defaultNoiseScale = 0.29858038f;

    // The established HISS-100 product normalization chooses a recovered wet
    // line of the same numerical 0.200 mVrms. That equality is explicit policy,
    // not a claim that the external board belongs inside Panasonic's
    // measurand. The constant below preserves the legacy numerical
    // normalization from uniform edge-noise amplitude to the wet line.
    static constexpr float productWetLineNoiseTargetAWeightedVrms =
        mn3009OutputNoiseAWeightedMaximumVrms;
    //
    // Stated at 192 kHz, which is what HQ targets from the 48 kHz host-rate
    // family and is also the engine's `noiseReferenceRateHz`. The combined
    // exact output support originally measured 0.3894 there: a numerical
    // transfer update, not a change to the part's 0.2 mVrms row or its noise
    // law. The later correction of noise steps removes host-grid folded
    // power (about 0.026 dB in the 48k/4x shipping silence fixture) without
    // renormalizing this amplitude or claiming a new hardware noise level.
    //
    // The legacy estimate was known to about +/-0.1% from a finite random
    // sequence. Fixed-seed 128 s measurements put the effective
    // transfer at 0.38948-0.38953 on the 176.4 kHz family and
    // 0.38937-0.38941 on the 192 kHz family. Four figures is all the
    // measurand supports, which is why the suites allow estimator margin on
    // the resulting product-policy assertion rather than fencing it exactly.
    static constexpr float productWetLineAWeightedTransfer = 0.3894f;

    // Amplitude of the uniform random sample each line writes at its own clock
    // edges, in model units. One equation, solved once: the recovered
    // A-weighted wet line in the ideal-follower reference equals the declared
    // product target. The finite support profile retains this source amplitude
    // and its real attenuation; it does not renormalize recovered hiss.
    // A separate fixed-100-kHz raw-node regression guards the part-output maximum.
    static constexpr float independentLineRandomAmplitude =
        productWetLineNoiseTargetAWeightedVrms
            / (nodeVoltsPerUnit * productWetLineAWeightedTransfer);

    // A live engine-quality change alters only the numerical sample grid.
    // `preserveState` retains the BBD buckets and all free-running phases/RNGs.
    // The grid histories, output correction and support state are deliberately
    // reinitialised under the engine's zero-gain transition. The exact support
    // coordinates are physical voltages, not timestep-embedded TPT carries;
    // preserving and reseeding them is a separate, still-unqualified policy.
    // The engine calls this from prepareToPlay so a later quality change only
    // selects fixed coefficients on the audio thread instead of solving matrix
    // exponentials there. The grids are host x {1, 2, 4} x `minimumFactor`,
    // the lowest factor the engine runs this host at.
    void prepareSupportRates(double hostSampleRate, int minimumFactor = 1) noexcept;
    // Configure before the first prepare(). Live changes would reinterpret
    // capacitor coordinates, so they are rejected, including after reset().
    [[nodiscard]] bool configureSupportProfile(ChorusSupportProfile) noexcept;
    [[nodiscard]] ChorusSupportProfile getSupportProfile() const noexcept
    { return supportProfile_; }
    // Select before the first prepare(); both lines retain this operating
    // prior across reset and rate changes. Lookup coefficients are prepared
    // outside processing. Legacy preserves existing reference fingerprints.
    [[nodiscard]] bool configureBbdTransferProfile(ChorusBbdTransferProfile) noexcept;
    [[nodiscard]] ChorusBbdTransferProfile getBbdTransferProfile() const noexcept
    { return lineA_.transferProfile; }
    // Fixed before prepare; reset and numerical rate changes retain the
    // signal-only gain prior without changing the bucket or noise laws.
    [[nodiscard]] bool configureBbdInsertionGainProfile(ChorusBbdInsertionGainProfile) noexcept;
    [[nodiscard]] ChorusBbdInsertionGainProfile getBbdInsertionGainProfile() const noexcept
    { return lineA_.insertionGainProfile; }
    void prepare(double sampleRate,
                 bool preserveState = false) noexcept;
    void reset(bool preserveLfoPhase = false) noexcept;

    // Advances one sample. `noiseScale` is the single master for every
    // declared chorus-noise component; 1.0 preserves the calibrated floor
    // and 0.0 removes it. A calibrated hardware noise reference exists for
    // one original chorus board; common/hum/spur source strengths remain
    // unidentified and are not synthesized.
    //
    // There is deliberately no separate storage-capacitance term. The MN3009's
    // C_gs is voltage dependent, but what that produces is distortion and a
    // little level-dependent high-frequency loss -- both of which the
    // datasheet's own distortion figures already measure on the complete part,
    // and which `bbdTransfer` is fitted to. Modelling it again on top would be
    // counting the same physics twice.
    // The cheap advance for a switched-off, fully settled effect. Once the
    // wet-mute glide has decayed to exactly zero, process() with mode Off
    // returns bit-exactly dryMixGain * input whatever the muted lines hold,
    // so skipping their BBD work changes nothing the player can hear now --
    // only the line history a later engage would start from. This advances
    // the free-running LFO, marks the wet path for a from-silence rebuild on
    // that engage, writes the settled output and returns true; it returns
    // false -- caller must run process() -- until the glide has settled.
    // The engine gates this behind the fast VCF tanh modes, so Exact keeps
    // the established always-running lines.
    // Each output keeps its own drawn dry leg (summerLegScale) here too.
    bool processBypassedWhenSettled(float input, float& left,
                                    float& right, float calibration = 0.0f,
                                    bool enableSummerLegSpread = false) noexcept;

    // IC40's mode-select output is independent of its mute output (Roland
    // service notes p. 13). The serial-board replay drives I/II even while
    // muted. Off disables this override; ordinary host controls retain their
    // existing last-engaged-mode behaviour. OneTwo is not an IC40 state.
    void setHardwareModeSelection(ChorusMode mode) noexcept
    {
        hardwareModeSelection_ = mode == ChorusMode::One || mode == ChorusMode::Two
                                   ? mode : ChorusMode::Off;
    }

    void process(float input, ChorusMode mode, float noiseScale,
                 float& left, float& right,
                 float calibration = 1.0f,
                 bool enableNarrowOneTwo = true,
                 bool enableMuteDrive = false,
                 bool enableLineGainSpread = false,
                 ChorusTimingProfile timingProfile = ChorusTimingProfile::Shipping,
                 bool enableClockMuteCircuit = false,
                 bool enableFiniteMuteDrive = false,
                 bool enableCorrelatedNoise = false,
                 float noiseTransferFraction = 0.0f,
                 float noiseTransferCorrelation = 1.0f,
                 bool enableFiniteTr5Drive = false,
                 bool enableContinuousMuteLoading = false,
                 bool enableClockSourceSpread = false,
                 bool enableInverterSpread = false,
                 bool enableLargeSignalWetSwitch = false,
                 bool enableSummerLegSpread = false,
                 bool enableClockDependentHiss = false,
                 bool useMeasuredModeHissLevels = false,
                 bool enableClockFeedthrough = false,
                 bool useMeasuredLineBalance = false,
                 bool monoWet = false) noexcept;

    // ------------------------------------------------------------------
    // The wet-mute drive, jack board p. 15. The CHORUS on/off line reaches
    // Tr6, then Tr5, an open-collector switch to -15 V on a node R50 10 kOhm
    // pulls to +15 V with C16 2.2 uF to the -15 V rail. That node crosses
    // R48 150 kOhm into C13 1 uF (to -15 V), then R49 560 kOhm into Tr4's
    // base with R42 39 kOhm to its -15 V emitter. Tr4's collector, R43
    // 100 kOhm to +15 V, drives the Tr11/Tr12 2SK30A gates through D4/D5:
    // Tr4 conducting pulls the gates to the negative rail and mutes the wet
    // return; Tr4 off lets the gates float to their sources and the JFETs
    // conduct. So the button reaches the JFETs only after two RCs and a
    // junction threshold:
    //   - chorus OFF: Tr5 opens; R50/C16 and R48/C13 exchange current in
    //     both directions, against R49+R42. The coupled network mutes when
    //     Tr4's base reaches one junction drop -- about 80.2 ms later;
    //   - chorus ON: Tr5 conducts through R46 330 Ohm. Both capacitor
    //     voltages remain continuous; C16 approaches about -14.04 V and C13
    //     about -14.23 V, un-muting about 121 ms after a settled OFF.
    // Both are legacy binary comparisons using the drawn parts and the 0.6 V
    // junction prior. The product finite collector/channel law below replaces
    // the software 5 ms glide; raw comparisons retain that declick policy. Toshiba specifies family pinch-off
    // -0.4...-5.0 V at VDS=10 V, ID=0.1 uA, 25C; Y/GR are IDSS grades,
    // not individual cutoff or installed switching-time measurements (OQ-20).
    // https://amptone.pl/templates/images/files/4686/1710237661-2sk30a-toshiba-6465.pdf#page=1
    // Off by default here so bare-chorus suites keep immediate switching; the
    // engine enables it. The passive two-node comparison includes R48's
    // loading back into C16 and R46's finite sink. The product also selects
    // the three-node clock-mute circuit below, including base-junction loads.
    // Tr5 saturation and installed junction voltages remain idealised. An
    // optional finite Tr5 base drive retains that saturation coordinate while
    // limiting the initial C16 sink current to the drawn R45/R44 drive. These
    // two-node timings are circuit priors, not original-unit measurements.
    // https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15
    static constexpr float muteDrivePullUpOhms = 10.0e3f;        // R50
    static constexpr float muteDriveSinkOhms = 330.0f;          // R46
    static constexpr float muteDriveNodeFarads = 2.2e-6f;        // C16
    static constexpr float muteDriveSeriesOhms = 150.0e3f;       // R48
    static constexpr float muteDriveHoldFarads = 1.0e-6f;        // C13
    static constexpr float muteDriveBaseOhms = 560.0e3f;         // R49
    static constexpr float muteDriveEmitterOhms = 39.0e3f;       // R42
    static constexpr float muteDriveRailVolts = 15.0f;
    static constexpr float muteDriveJunctionVolts = 0.6f;
    // Roland jack-board p.15: Tr6's conducting collector supplies R45 100k,
    // Tr5's base; R44 47k bleeds that base to its -15 V emitter. With the
    // established ideal Tr6 saturation and 0.6 V Vbe priors, its available
    // Ib is (30-.6)/100k - .6/47k = 281.234 uA. It cannot support the ~88 mA
    // initial R46 demand from the loaded Off equilibrium at beta=150.
    // Beta=150 reuses the SAME listed 2SC1815 typical specimen used for Tr4,
    // not an identified installed transistor (Y=120..240, GR=200..400 at
    // 6 V/2 mA; current gain falls at high Ic). The source curves therefore
    // qualify a nominal switching prior; beta 120/200 sensitivity is tested.
    // Tr6 needs only the R45 current (~294 uA); its driver, finite VCEsat,
    // temperature dependence and high-current beta rolloff remain idealised.
    // https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15
    // https://media.digikey.com/pdf/Data%20Sheets/Toshiba%20PDFs/2SC1815.pdf#page=2
    static constexpr double tr5BaseFeedOhms = 100000.0; // R45
    static constexpr double tr5BaseBleedOhms = 47000.0; // R44
    static constexpr double tr5NominalCurrentGain = 150.0;
    static constexpr double tr5BaseCurrentAmps =
        (30.0 - 0.6) / tr5BaseFeedOhms - 0.6 / tr5BaseBleedOhms;
    [[nodiscard]] static constexpr double tr5AvailableBaseCurrent() noexcept
    {
        // Use exact decimal component/junction coordinates here; the legacy
        // float threshold constants retain their existing raw chronology.
        return tr5BaseCurrentAmps;
    }
    static constexpr double tr5CollectorCurrentLimit =
        tr5NominalCurrentGain * tr5BaseCurrentAmps;
    static constexpr double tr5CurrentLimitNodeVolts =
        -15.0 + 330.0 * tr5CollectorCurrentLimit;
    // Tr4 conducts once C13 stands one junction drop, scaled by the R49/R42
    // divider, above the negative rail: -15 + 0.6 * 599/39 = -5.785 V.
    static constexpr float muteDriveThresholdVolts =
        -muteDriveRailVolts
        + muteDriveJunctionVolts
              * (muteDriveBaseOhms + muteDriveEmitterOhms)
              / muteDriveEmitterOhms;
    // C13 sees R48 against R49+R42: 120.0 ms.
    static constexpr float muteDriveHoldSeconds =
        muteDriveHoldFarads
        * (muteDriveSeriesOhms * (muteDriveBaseOhms + muteDriveEmitterOhms)
           / (muteDriveSeriesOhms + muteDriveBaseOhms + muteDriveEmitterOhms));
    // With Tr5 open, R50, R48, R49 and R42 form one series DC path.
    // C16 therefore rests below +15 V: treating it as an ideal +15 V
    // source would overcharge C13 and delay the next return opening.
    [[nodiscard]] static constexpr double muteDriveMutedNodeRestVolts() noexcept
    {
        return muteDriveRailVolts - 2.0 * muteDriveRailVolts
            * muteDrivePullUpOhms
            / (muteDrivePullUpOhms + muteDriveSeriesOhms
               + muteDriveBaseOhms + muteDriveEmitterOhms);
    }
    // Tr5 conducting: R46 and R48+R49+R42 are parallel paths from C16
    // to -15 V; R50 continues sourcing from +15 V. No extra fitted voltage
    // or transistor resistance is needed to restore the drawn R46.
    [[nodiscard]] static constexpr double muteDriveConductingNodeRestVolts() noexcept
    {
        const double sink = 1.0 / muteDriveSinkOhms
            + 1.0 / (muteDriveSeriesOhms + muteDriveBaseOhms
                     + muteDriveEmitterOhms);
        return -muteDriveRailVolts + 2.0 * muteDriveRailVolts
            / (1.0 + muteDrivePullUpOhms * sink);
    }
    // C13's rest for a fixed Tr5 node voltage.
    [[nodiscard]] static constexpr double muteDriveHoldRestVolts(
        double nodeVolts) noexcept
    {
        const double lower = muteDriveBaseOhms + muteDriveEmitterOhms;
        return (nodeVolts * lower - muteDriveRailVolts * muteDriveSeriesOhms)
             / (lower + muteDriveSeriesOhms);
    }
    [[nodiscard]] bool muteDriveMuted() const noexcept { return muteDriveMuted_; }

    // Optional completion of the same p.15 circuit: D3's cathode is at C16,
    // its anode reaches C15 through R41; R47 bypasses that diode/resistor pair.
    // C15 also loads BOTH Tr23/Tr28 330k/33k base dividers. Those transistors
    // clamp the clock oscillators while the wet-return switch remains separate.
    // The topology/parts are anchored; D3 and both ideal transistor switches
    // reuse the existing 0.6 V junction prior. Once a base reaches that voltage,
    // its junction clamps the divider and loads C13/C15 through the upper
    // resistor alone. This is a constant-Vbe approximation, not a beta model.
    // Tr23/Tr28's local negative supplies (R99/R108 100 Ohm) are approximated
    // as -15 V; oscillator supply-current drops, nonzero Tr5 saturation,
    // junction curves, clock restart phase, leakage and installed switching
    // times remain unmeasured. Stopped buckets retain charge without decay.
    static constexpr double clockMuteBypassOhms = 330000.0;     // R47
    static constexpr double clockMuteDiodeSeriesOhms = 10000.0; // R41
    static constexpr double clockMuteFarads = 2.2e-6;           // C15
    static constexpr double clockMuteBaseOhms = 330000.0;      // R130/R146
    static constexpr double clockMuteEmitterOhms = 33000.0;    // R131/R145
    static constexpr double clockMuteThresholdVolts = -muteDriveRailVolts
        + muteDriveJunctionVolts * (clockMuteBaseOhms + clockMuteEmitterOhms)
            / clockMuteEmitterOhms;
    [[nodiscard]] bool clocksStopped() const noexcept { return clocksStopped_; }

    // ------------------------------------------------------------------
    // Panasonic specifies the MN3009's insertion loss as Min -4 / Typ 0 /
    // Max +4 dB (the same table the noise row is read from), and there is
    // no wet-level trim on the jack board -- VR1/VR2 set bias only -- so the
    // two lines' wet returns differ by whatever their two parts drew. The
    // absolute wet level is already a normalised policy (OQ-04), so what is
    // modelled is only the two parts' RELATIVE offset: one fixed-seed draw,
    // applied +/- half to the two lines. Its full span is voiced at the same
    // conservative fraction of the anchored bound the IR3109 stage
    // capacitors use (0.02 inside 0.05), scaled by Unit Character.
    static constexpr float lineInsertionGainBoundDb = 4.0f;
    static constexpr float lineInsertionGainSpreadDb = 1.6f;
    [[nodiscard]] static float lineInsertionGainDraw() noexcept;
    // The identified unit's two lines sit closer than that draw (+1.56 dB,
    // line A over B). Across #439522's sixteen factory-bank captures the
    // single notes' L-R level moves -0.21 dB (mode I, 39 patches) and
    // -0.35 dB (mode II, 23) from the 64 chorus-off patches, which cancels
    // the recording chain's own imbalance; the engine with the draw moved
    // +1.02 and +0.79 dB (hardware minus engine -1.20 dB, s.e. 0.09). The
    // comb depth of steady harmonics at 0.8-3.15 kHz, which reads each
    // channel's wet/dry ratio directly, agrees: left over right +0.2 to
    // +0.3 dB on the capture against -1.1 to -1.5 dB. With this offset the
    // shift reads -0.13 / -0.30 dB (hardware minus engine -0.06 dB, s.e.
    // 0.08). The captures cannot split the two MN3009s from IC6's wet legs,
    // whose draws stay, so this is the lines' offset given those legs.
    // Selected by useMeasuredChorusLineBalance and scaled by Unit Character
    // like the draw (Tools/AnalyzeChorusBankEvidence.py balance, comb).
    static constexpr float measuredLineInsertionGainOffsetDb = -0.25f;
    // The same fixed-seed bipolar hash for any other jack-board part, keyed
    // by its designator so every part keeps its own draw.
    [[nodiscard]] static float componentDraw(std::uint32_t designator) noexcept;

    // The jack board's plain resistors are R20J, +/-5 % (the notes' parts
    // legend, p. 12). Draw each one inside the 3 % class the voice cards use
    // for their untrimmed legs, scaled by Unit Character. A voiced class
    // inside an anchored bound, not a measured population.
    static constexpr double carbonResistorToleranceClass = 0.03;
    [[nodiscard]] static double drawnResistance(double nominalOhms,
        std::uint32_t designator, float calibration) noexcept;

    // Each line has its own clock oscillator (p. 15): Tr19 with R123 1.8k /
    // R124 8.2k / R125 10k charging C53 150 pF for IC9, Tr24 with R136 /
    // R137 / R138 of the same values charging C57 for IC11. Ignoring base
    // current, the PNP source gives I0 = (15 R_top/(R_top + R_ground) - Vbe)
    // / R_emitter, and every clock period is C (V_upper - V_lower) / I0, so
    // a line's whole delay -- centre and sweep alike -- scales as 1/I0. No
    // trimmer reaches it. The divider subtracts Vbe from 2.29 V, which makes
    // I0 1.18 times as sensitive to R123/R125 as to R124. C53/C57 print no
    // class letter and the reset dead time (0.3-2.5 us) is under 0.1 % of
    // the delay; neither is drawn. Vbe is DerivedNominal's 0.65 V prior.
    static constexpr double clockSourceTopOhms = 1800.0;      // R123/R136
    static constexpr double clockSourceEmitterOhms = 8200.0;  // R124/R137
    static constexpr double clockSourceGroundOhms = 10000.0;  // R125/R138
    static constexpr double clockSourceRailVolts = 15.0;
    static constexpr double clockSourceVbeVolts = 0.65;
    [[nodiscard]] static double clockSourceAmps(double topOhms,
        double emitterOhms, double groundOhms) noexcept;

    // IC2a hands line B its triangle through R10 33k in and R9 33k (with C4
    // 220 pF, a 21.9 kHz pole) in feedback, so TP3 = -(R9/R10) TP4 and line
    // B's sweep -- not its centre -- carries the pair's ratio. Line A takes
    // TP4 directly. R128/R148 1k into the 33k threshold bleeds move either
    // sweep by under 0.1 % across the class and are not drawn.
    static constexpr double inverterOhms = 33000.0;  // R9 and R10

    // Each line's delay and sweep multipliers from its drawn parts, each pair
    // normalised to a geometric mean of one: the selected timing coordinates
    // are the pair's effective fit, so only the lines' relative offsets are
    // new. Exactly one at Unit Character zero.
    struct LineTimingScale
    {
        double delayA { 1.0 };
        double delayB { 1.0 };
        double sweepA { 1.0 };
        double sweepB { 1.0 };
    };
    [[nodiscard]] static LineTimingScale lineTimingScale(
        float calibration, bool clockSources, bool inverter) noexcept;

    // The one usable real-instrument observation of this circuit's noise:
    // mode II's output floor was reported about 3.95 dB above mode I's, on
    // Panasonic parts and again on Xvive parts (OQ-03; the printed pairs give
    // 3.96 and 3.95 dB). The unchanged capture chain makes the relative delta
    // usable even though its absolute dBFS figures and true-peak statistic
    // cannot calibrate this model. Apply 3.95 dB empirically by default while
    // leaving mode I's explicit recovered-wet-line product normalization
    // untouched. The I+II product extension retains the mode-II noise profile
    // as a compatibility choice, not an original JUNO-106 noise calibration.
    // A same-chain capture at a third, artificial modulation rate could test
    // whether the lift follows sweep slope or comes from the mode-switch
    // network. No component mechanism currently supports scaling noise with
    // LFO rate, so the empirical mode factor remains the only implemented law.
    static constexpr float measuredModeTwoNoiseDeltaDb = 3.95f;
    static constexpr float measuredModeTwoNoiseGain = 1.57579602f;
    // The identified unit contradicts that lift. #439522's original chorus
    // board, in the April 2026 factory-bank captures, idles at the same
    // level in both modes: A-weighted 20 Hz-20 kHz idle floors of the
    // short-release, noise-free patches read -82.50 dBFS (19 mode-I patches,
    // s.e. 0.09 dB) and -82.46 dBFS (5 mode-II patches, s.e. 0.08 dB) at one
    // recording gain, where the engine reads them 3.93 dB apart. Selected by
    // useMeasuredChorusModeHissLevels; the clone figure stays for the
    // historical profiles.

    // Each line's hiss follows its own clock. In the same captures the
    // 2-16 kHz hiss in the gaps between notes swings with the sweep, the two
    // channels in antiphase: fitting L-R in dB, 50 ms frames, to a triangle
    // at the mode's rate gives a half-swing of 12.41 dB in mode I (12
    // patches, 11.75-13.17) and 12.33 dB in mode II (2 patches), each fit
    // within 0.3-0.5 dB RMS. An iid draw per output event (the
    // held-staircase density variance/fcp) gives 4.3 dB through this engine.
    // The per-event variance therefore grows as the clock falls, as
    // fcp^-hissClockExponent, the exponent being the one that reproduces the
    // 12.41 dB half-swing through this engine at the measured sweep. Storage
    // time alone (dark-current shot noise, exponent 1) gives about 10 dB, so
    // the exponent is an effective law for this board, not an identified
    // microscopic split between storage and transfer noise (OQ-03). The
    // reference keeps each line's sweep-averaged noise power, and so the
    // existing HISS calibration, unchanged.
    static constexpr double hissClockExponent = 1.44;

    // Clock feedthrough. Each MN3009's output carries a level proportional
    // to its clock frequency, and C28/C25 pass its changes to the mixer. In
    // the same captures every idle window of a chorus-on patch holds a thump
    // at a sweep turnaround (17 of 19 mode-I windows): a first lobe peaking
    // 20 ms after onset, always negative, in the channel whose clock is at
    // its fastest. A level proportional to the clock, f = cellPairs / delay,
    // explains what was measured: the slope of f jumps ((c + s)/(c - s))^2
    // more at the fast turnaround than the slow one, so the other channel
    // sees -0.07 of it (measured -0.07, mode I), and the jump scales with
    // the LFO rate, so mode II's lobe is 1.62x mode I's (measured 1.63).
    // The coefficient is fitted to mode I's idle floor at 30-100 Hz (55-65
    // Hz excluded), where neither the hardware's coupling nor the recording
    // chain's high-pass shapes it; the engine then reads mode II 0.6-1.6 dB
    // under the capture there, unfitted. Below 20 Hz the capture falls
    // under the engine by the recording chain's own high-pass. In wet-line
    // units per hertz; the microscopic source (gate-to-output charge per
    // transfer, the output follower's bias) is not identified.
    static constexpr double clockFeedthroughPerHz = 9.7e-7;
    [[nodiscard]] static constexpr float measuredModeNoiseGain(
        ChorusMode mode) noexcept
    {
        return chorusTwoEngaged(mode) ? measuredModeTwoNoiseGain : 1.0f;
    }

    // The nominal (unmodulated) delay in seconds for a clock frequency.
    [[nodiscard]] static constexpr float delaySecondsForClock(float clockHz) noexcept
    {
        return static_cast<float>(cellPairs) / clockHz;
    }
    [[nodiscard]] static constexpr float clockForDelaySeconds(float seconds) noexcept
    {
        return static_cast<float>(cellPairs) / seconds;
    }

    // ------------------------------------------------------------------
    // The modulation oscillator, from Service Notes p. 15 (jack board, IC1
    // TL062CP and IC2a M5218L). The p.4 parts list names TL-062CP, Roland
    // part 15189119; p.15 abbreviates IC1 as "062".
    // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=4
    //
    // IC1b integrates: C3 sits across pins 6 and 7 and pin 5 is grounded.
    // IC1a compares: R6 47 kOhm returns its own output to pin 3, and R7 33 kOhm
    // brings the integrator's output to that same node, so pin 3 is a summing
    // junction weighed against the grounded pin 2 -- the classic two-resistor
    // Schmitt. (An earlier transcription placed R7 on pin 2 with R15 dividing
    // pin 3 down; `lfoThresholdRatio` below records why that reading is
    // falsified.) That is an integrator-plus-comparator pair, whose capacitor
    // is charged from a constant current for the whole of each half cycle. Its
    // output is a straight, symmetric triangle -- not the exponential segments
    // an RC relaxation oscillator would give -- and `triangle()` below is that
    // shape.
    // IC2a then inverts it once through R10/R9 33 kOhm, so the second line's
    // modulation is the first's, inverted at the ratio R9/R10, rather than an
    // independent oscillator: TP4 carries the triangle and TP3 its inverse
    // (see inverterOhms for the drawn ratio).
    //
    // The CHORUS I/II line drives JFET Tr1 through D1/Tr2/R2. R4 680 kOhm
    // runs from the R5/R8 junction to Tr1's drain -- the mode shunt -- and R3
    // 2.2 MOhm is Tr1's gate-source bleed: conducting, Tr1 grounds the
    // junction through R4 alone; off, the leg reaches ground through R4 + R3.
    // (An earlier reading had Tr1 shorting R3 itself; the original-page pass
    // relabelled the legs without moving a single value.) R5 reaches the
    // integrator's virtual ground through R8, so both legs terminate at 0 V
    // and the charging current sees
    //
    //     R_eff = R8 * R5 / (R_sh || R8) + R8 ,
    //
    // with R_sh = R4 alone while Tr1 conducts and R4 + R3 while it does not.
    // The p. 13 mode table does not label which logic level conducts Tr1; the
    // assignment rests on the derived R_eff pair matching the measured rates,
    // with the larger R_eff -- the slower leg -- as mode I.
    static constexpr double lfoSeriesOhms = 1.0e6;         // R5
    static constexpr double lfoIntegratorOhms = 2.2e6;     // R8
    static constexpr double lfoShuntOhms = 680.0e3;        // R4
    static constexpr double lfoModeShuntOhms = 2.2e6;      // R3, in the leg only in II
    // R7 / R6. The comparator trips where its summing node crosses the
    // grounded inverting input, so the triangle spans +/- (R7/R6) of the
    // saturated output and the oscillation is f = 1 / (4 * beta * R_eff * C3).
    //
    // An earlier transcription read R7 as reaching the inverting pin instead,
    // with R15 1 kOhm dividing the non-inverting one down to beta = 1/48. That
    // reading is falsified twice over: evaluating f with it puts both modes
    // some 34x above every rate ever reported for this family, and the netlist
    // of the sister board's clone (gligli/juno-chorus-clone, the Juno-60
    // chorus board this circuit is shared with) wires 47k from the comparator
    // output and 33k from the triangle into one non-inverting summing node
    // with the inverting input grounded, and has no divider resistor on that
    // node at all. The mode *ratio* is unaffected either way; the scale below
    // is not.
    static constexpr double lfoComparatorFeedbackOhms = 47.0e3;   // R6
    static constexpr double lfoComparatorTriangleOhms = 33.0e3;   // R7
    static constexpr double lfoThresholdRatio =
        lfoComparatorTriangleOhms / lfoComparatorFeedbackOhms;

    // C3, the integrator capacitor. The 106's own page prints it in Roland's
    // bare ".1" form beside C4's "220P" -- confirmed on the original First
    // Edition p. 15 scan -- and the sister
    // board clone's netlist carries 100 nF in exactly this position, across
    // the integrator's pins 6 and 7. The derivation below corroborates the
    // value against two independent measured rate pairs: scope readings of a
    // 106-chorus clone (0.537/0.879 Hz) land within 3%, and the JUNO-60's own
    // measured pair implies timing resistances in the same family as
    // lfoTimingOhms() under the same beta and C3.
    static constexpr double lfoIntegratorFarads = 0.1e-6;

    [[nodiscard]] static constexpr double lfoTimingOhms(bool modeOne) noexcept
    {
        const double shunt = modeOne ? lfoShuntOhms
                                     : lfoShuntOhms + lfoModeShuntOhms;
        const double parallel = shunt * lfoIntegratorOhms
                              / (shunt + lfoIntegratorOhms);
        return lfoIntegratorOhms * lfoSeriesOhms / parallel + lfoIntegratorOhms;
    }

    // 6.4352941 MOhm over 3.9638889 MOhm. This ratio is the JUNO-106's own,
    // derived from its own schematic, and derivedRateHz() below sets the
    // absolute scale from the same circuit -- nothing here is borrowed any
    // more. The sibling's measured pair implies 1.682, which agrees to
    // about 3.6% -- close enough to say the two instruments share this circuit,
    // not close enough to keep using the sibling's decimals here.
    [[nodiscard]] static constexpr double modeRateRatio() noexcept
    {
        return lfoTimingOhms(true) / lfoTimingOhms(false);
    }

    // The absolute modulation rate, from this instrument's own circuit alone:
    // f = 1 / (4 * beta * R_eff * C3), which lands 0.55329 Hz for mode I and
    // 0.89826 Hz for mode II. Mode I integrates through the larger resistance
    // and is the slower leg.
    [[nodiscard]] static constexpr double derivedRateHz(bool modeOne) noexcept
    {
        return 1.0 / (4.0 * lfoThresholdRatio * lfoTimingOhms(modeOne)
                      * lfoIntegratorFarads);
    }

    // The JUNO-60's measured rates. They no longer supply this model's scale
    // -- derivedRateHz() does -- and stay only as the comparison pair the
    // suites hold the derivation against: the sibling's own 1.682 ratio must
    // stay superseded, and its scale must stay retired rather than quietly
    // drifting back in.
    static constexpr double siblingMeasuredRateOneHz = 0.513;
    static constexpr double siblingMeasuredRateTwoHz = 0.863;

    // Modulation constants per panel mode, exposed so the suites can assert
    // them against the documented figures rather than re-deriving them.
    struct ModeSettings
    {
        float rateHz { 0.0f };
        float centreDelaySeconds { 0.0f };
        float sweepSeconds { 0.0f };
        float wetGain { 0.0f };
    };

    // Optional offline comparison of the identified A11 Mode-I timing.
    // Off/II/I+II keep their ordinary programs; nothing is inferred for them.
    [[nodiscard]] static ModeSettings settingsFor(
        ChorusMode mode, ChorusTimingProfile timingProfile = ChorusTimingProfile::Shipping) noexcept;

    // The legacy low-rate input fallback, exposed as a coefficient and a
    // single step so the suites can measure where its corner actually lands
    // rather than trusting that the two match. They agree for one pairing:
    // this coefficient belongs to this recursion and to no other.
    [[nodiscard]] static float onePoleG(float cutoffHz, float sampleRate) noexcept;
    static float supportFilterStep(float& state, float input, float g) noexcept;
    // C28/C25 couple the two reconstructed wet lines into 22 kOhm bleeds.
    // When the series JFET is on, IC6's 39 kOhm wet input loads that node too.
    [[nodiscard]] static float wetOutputCouplingCornerHz(
        bool wetConnected) noexcept;

    // One of the emitter-follower two-pole sections either side of the line.
    // Each is an equal-resistor Sallen-Key, so its Q is fixed by the ratio of
    // its two capacitors alone: Q = 0.5 * sqrt(C_feedback / C_shunt).
    using BiquadCoefficients = protocodus::dsp::filters::TptSvfCoefficients<float>;
    [[nodiscard]] static BiquadCoefficients sallenKeyCoefficients(
        float cutoffHz, float q, float sampleRate) noexcept;
    [[nodiscard]] static float sallenKeyQ(float feedbackFarads,
                                          float shuntFarads) noexcept;

    // Legacy topology-preserving input section, taken at its lowpass output.
    // Two states advance together; the exact continuous support uses physical
    // six-state coordinates instead.
    struct BiquadState
    {
        float s1 { 0.0f };
        float s2 { 0.0f };
        void reset() noexcept { s1 = 0.0f; s2 = 0.0f; }
    };
    static float biquadStep(BiquadState&, float input,
                            const BiquadCoefficients&) noexcept;

    // Every coefficient the two chains need, built once per prepare(). The
    // sections are fixed networks -- nothing on the panel reaches them -- so
    // there is nothing to recompute per sample.
    struct SupportChain
    {
        struct DenseInputMap
        {
            // Scalar row of the same augmented exponential used by the HQ
            // endpoint integrator: six old capacitor states, four input
            // samples and four residual-current samples for each transistor.
            // Taylor powers 0..10 plus an accepted-endpoint correction give
            // the degree-11 interval below. Coefficients are prepare-only.
            std::array<std::array<double, 18>, 11> outputByPower {};
            bool available { false };
        };
        struct NonlinearFollowerPorts
        {
            // Junction differences and capacitor states use model units
            // (2.6 V/unit). Current residuals use amperes / 2.6, so these
            // maps retain the physical nodal conductances and capacitances.
            std::array<double, 2> collectorCurrentAmps {};
            std::array<std::array<double, 6>, 2> junctionByState {};
            std::array<double, 2> junctionByInput {};
            std::array<std::array<double, 2>, 2> junctionByCurrent {};
            // Includes the endpoint current's effect through stateByCurrent.
            std::array<std::array<double, 2>, 2> endpointJunctionByCurrent {};
            std::array<std::array<double, 6>, 2> stateByPreviousCurrent {};
            std::array<std::array<double, 6>, 2> stateByCurrent {};
            std::array<double, 2> outputByCurrent {};
            // HQ residual current uses the same four-point interpolation as
            // the input. Endpoint-linear weights above also re-prime history
            // after reset or a load change without reinterpreting cap charge.
            std::array<std::array<std::array<double, 6>, 2>, 4> cubicStateByCurrentSample {};
            std::array<std::array<double, 2>, 2> cubicEndpointJunctionByCurrent {};
            bool cubicResidual { false };
            std::uint8_t topology { 0 }; // 1=input, 2=muted, 3=connected
            bool enabled { false };
        };

        struct NonlinearState
        {
            std::array<double, 2> previousCurrent {};
            std::array<double, 2> previous2Current {};
            std::array<double, 2> previous3Current {};
            // Dimensionless delta(Ve-Vb)/VT, not a voltage in model units.
            std::array<double, 2> junctionThermalVolts {};
            std::uint8_t currentHistoryDepth { 0 };
            // Diagnostics reset with support history; maximum is per Newton
            // solve, not the sum of iterations taken by an entire audio frame.
            std::uint32_t fallbackCount { 0 };
            std::uint32_t maximumIterations { 0 };
            std::uint8_t topology { 0 };
            bool valid { false };
        };

        struct HeldOutputMap
        {
            // G(T*theta)=sum_{k=0}^{17} A^k*b*T^(k+1)*theta^(k+1)/(k+1)!.
            // Six prepared scalar polynomials integrate each actual held step.
            // A tiny theta^19 correction retains the stored DC equilibrium.
            std::array<std::array<double, 6>, 18> byPower {};
            std::array<double, 6> fullIntervalDrive {};
            std::array<double, 6> endpointCorrection {};
            bool available { false };
            [[nodiscard]] std::array<double, 6> valueAt(double age) const noexcept;
        };

        struct ExactTransition
        {
            std::array<std::array<double, 6>, 6> stateByColumn {};
            std::array<std::array<double, 6>, 4> driveBySample {};
            // Finite followers need the loaded emitter-node readout, rather
            // than equating a transistor's base and emitter. These fields do
            // not alter the legacy ideal-coordinate processing path.
            std::array<double, 6> outputByState {{ 0, 0, 0, 0, 1, -1 }};
            double outputDirect { 0.0 };
            bool finiteReadout { false };
            HeldOutputMap heldOutputMap {};
            NonlinearFollowerPorts nonlinear {};
        };

        float inputCouplingG { 0.001f };    // C44 / R120, wet path only
        float passiveG { 0.1f };            // R122 / C52, ahead of the line
        // Inverse trapezoidal nodal system for the two unbuffered input
        // capacitors, plus its input drive. Stored separately from the
        // isolated pole coefficients used to define low-rate prewarping.
        std::array<std::array<double, 2>, 2> inputCouplingInverse {};
        std::array<double, 2> inputCouplingDrive {};
        // Legacy TPT coefficients retained only for the low-rate input policy.
        // The output side is exclusively the exact continuous transition.
        BiquadCoefficients antiAliasFirst {};
        BiquadCoefficients antiAliasSecond {};
        ExactTransition exactInput {};
        DenseInputMap denseInput {};
        ExactTransition bilinearInput {};
        ExactTransition exactOutputMuted {};
        ExactTransition exactOutputConnected {};
        // Numerical conductance grid, not extra physical components. Linear
        // interpolation retains continuous cap/current coordinates as the
        // series JFET moves between open and 39k loading.
        static constexpr std::size_t wetConductanceIntervals = 16;
        std::array<ExactTransition, wetConductanceIntervals + 1> wetConductance {};
        // Prepared with the audio support at every cached numerical rate, so
        // live quality changes also avoid building the control transition.
        std::array<std::array<double, 2>, 2> muteDriveOpenTransition {};
        std::array<std::array<double, 2>, 2> muteDriveConductingTransition {};
        struct ClockMuteTransition
        {
            // Augmented affine matrices act on [C16, C13, C15, 1].
            std::array<std::array<double, 4>, 4> generator {};
            std::array<std::array<double, 4>, 4> transition {};
            std::array<double, 3> equilibrium {};
        };
        // Indices 0..15 retain the raw region bits (bit 3: Tr5 conducting;
        // bit 2: both clock bases clamped; bit 1: Tr4 base clamped; bit 0:
        // D3 conducting). 16..23 are the eight additional Tr5 current-limited
        // regions with the same lower three bits. Tr5-open duplicates are
        // unnecessary. The limit is an affine current source, not a slew time.
        // Prepared here so a live quality change constructs no exponential.
        std::array<ClockMuteTransition, 24> clockMuteTransitions {};
    };
    [[nodiscard]] static SupportChain supportChainFor(
        float sampleRate,
        ChorusSupportProfile = ChorusSupportProfile::IdealFollowers) noexcept;

    // Immutable dense extension of ONE completed HQ input-filter interval.
    // Both asynchronous BBD lines query this same physical node without
    // advancing capacitor/current histories. Fraction 0 is the previous
    // endpoint, fraction 1 the current accepted endpoint. Residual currents
    // retain the endpoint integrator's cubic (or startup linear) polynomial;
    // this is not an additional nonlinear solve at each fractional instant.
    struct InputCaptureInterval
    {
        static constexpr int degree = 11;
        std::array<double, degree + 1> outputByPower {};
        double initialOutput { 0.0 };
        double finalOutput { 0.0 };
        bool enabled { false };
        [[nodiscard]] double valueAt(double fraction) const noexcept;
    };

    // Tr11/Tr12 are SERIES wet-return switches, p15: C28/C25 and
    // R103/R81 sit before their channel; R72/R74 sit after it. The driven
    // raw binary gate is the existing nominal junction model. Product finite
    // drive reports its named approximate incremental channel conductance.
    // Neither is an identified installed transient/leakage curve. Read after process(), so
    // IC6 follows the delayed drive rather than the button command.
    // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=15
    [[nodiscard]] bool isWetInputConnected() const noexcept { return !muteDriveMuted_; }
    [[nodiscard]] double wetInputConductanceRatio() const noexcept
    { return finiteMuteDriveEnabled_ ? wetInputConductanceRatio_ : (muteDriveMuted_ ? 0.0 : 1.0); }
    [[nodiscard]] double muteGateVolts() const noexcept { return muteGateVolts_; }

    // Prepare-only physical support quadrature is cached independently of
    // host rate. The interpolation changes no noise draw or packet history.
    static constexpr std::size_t noiseMomentIntervals = 1024;
    [[nodiscard]] double bucketNoiseCosineMoment(double clockHz) const noexcept;

    [[nodiscard]] double getLfoPhase() const noexcept { return lfoPhase_; }

private:
    friend struct YouKnowTestAccess;
    void processImpl(float input, ChorusMode mode, float noiseScale,
                     float& left, float& right,
                     float calibration,
                     bool enableNarrowOneTwo,
                     bool enableMuteDrive,
                     bool enableLineGainSpread,
                     ChorusTimingProfile timingProfile,
                     bool enableClockMuteCircuit,
                     bool enableFiniteMuteDrive,
                     bool enableCorrelatedNoise,
                     float noiseTransferFraction,
                     float noiseTransferCorrelation,
                     bool enableFiniteTr5Drive,
                     bool enableContinuousMuteLoading,
                     bool enableClockSourceSpread,
                     bool enableInverterSpread,
                     bool enableLargeSignalWetSwitch,
                     bool enableSummerLegSpread,
                     bool enableClockDependentHiss,
                     bool useMeasuredModeHissLevels,
                     bool enableClockFeedthrough,
                     bool useMeasuredLineBalance,
                     bool monoWet,
                     bool forceScalarPair) noexcept;
    void advanceMuteDrive(bool commandMute) noexcept;
    void advanceClockMuteDrive(bool commandMute) noexcept;
    void updateWetGate() noexcept;
    [[nodiscard]] const SupportChain::ExactTransition& finiteWetTransition(
        double previousConductanceRatio = -1.0) noexcept;

    // The two parasitic mechanisms inside the BBD, kept as separate pure
    // steps so the circuit suite can check them against the part's distortion
    // and frequency-response figures without the support filters obscuring the
    // result.
    [[nodiscard]] static float bbdTransfer(float input) noexcept;
    [[nodiscard]] static float bbdServicedBiasTransfer(float input) noexcept;
    [[nodiscard]] static float bbdServicedBiasAsymmetricTransfer(float input) noexcept;
    static float transferLossStep(float& state, float input) noexcept;
    // Reconstruct the already support-filtered input at an asynchronous BBD
    // edge from the current and three preceding numerical samples.  The edge
    // lies inside the completed previous-to-current interval, so this causal
    // four-point Lagrange interpolation needs neither lookahead nor latency.
    [[nodiscard]] static float interpolateBbdInput(
        float current, float previous, float previous2, float previous3,
        double ageInSamples) noexcept;
    [[nodiscard]] static double bbdPolyBlepResidual(
        double distanceInSamples) noexcept;

    // Continuous clock for one completed sample plus the two-sample BLEP
    // lookahead. Each LFO flank gives an affine delay and a hyperbolic clock.
    // At most one triangle cusp lies in this horizon at every supported rate.
    // Integrating and inverting that clock places both complementary edges;
    // an interval-average frequency gets the count right but not their ages.
    struct ClockTrajectory
    {
        double cyclesPerDelay {}; // 128 / sampleRate
        double initialDelay {};
        double delaySlope {}; // delay change per numerical sample
        double cuspSample {};
        double cuspDelay {};
        double cyclesToCusp {};
        double intervalCycles {};
        double initialSamplesPerCycle {};
        double slopePerCycle {};
        double cuspSamplesPerCycle {};
        [[nodiscard]] static ClockTrajectory make(double phase, double rate,
            double centre, double sweep, double sampleRate, double side) noexcept;
        [[nodiscard]] double cyclesAt(double sample) const noexcept;
        [[nodiscard]] double sampleAt(double cycles) const noexcept;
    };

    // One bucket-brigade line: a shift register of cell pairs clocked
    // asynchronously to the host rate, with the input resampled onto the clock
    // grid and the output held between clock edges exactly as the part does.
    struct Line
    {
        ChorusBbdTransferProfile transferProfile { ChorusBbdTransferProfile::Legacy };
        ChorusBbdInsertionGainProfile insertionGainProfile {
            ChorusBbdInsertionGainProfile::UnityReference };
        float signalInsertionGain { 1.0f };
        struct BlepEvent
        {
            float jump { 0.0f };
            double ageInSamples { 0.0 };
        };

        struct OutputEvent
        {
            double jump {};
            double ageInSamples {};
        };
        std::array<OutputEvent, maximumHalfCycleEventsPerSample> outputEvents {};
        int outputEventCount { 0 };
        std::array<float, cellPairs> cells {};
        // Most recently captured input slot. Integer clock phase captures
        // input; half-integer phase reads the next slot for the output hold.
        int writeIndex { 0 };
        double clockPhase { 0.0 };
        float held { 0.0f };
        float previousInput { 0.0f };
        float previousInput2 { 0.0f };
        float previousInput3 { 0.0f };
        // The output has the tap-summing pole followed by two Sallen-Key
        // sections. The wet input's own coupling high-pass and five low-pass
        // poles are shared by the two lines and live on the Chorus: see
        // `InputSupport` below.
        //
        // The BBD's clock-grid images are physical and remain in the modeled
        // staircase. Sampling that asynchronous staircase on the numerical
        // grid creates a second, non-physical family of aliases. A short
        // HQ integrates the literal held steps through the output network
        // before sampling it. Lower grids retain polyBLEP reconstruction to
        // suppress their larger simulation aliases. Its history is numerical
        // state: unlike buckets,
        // clock phase, transfer loss and held noise, it is cleared when the
        // engine changes processing rate.
        std::array<double, 6> exactOutputState {};
        SupportChain::NonlinearState nonlinearOutput {};
        double exactOutputPrevious { 0.0 };
        double exactOutputPrevious2 { 0.0 };
        double exactOutputPrevious3 { 0.0 };
        float transferState { 0.0f };
        std::uint32_t noiseState { 0x9e3779b9u };
        std::uint32_t transferNoiseState { 0xd1b54a35u };
        float previousTransferNoise { 0.0f };
        ChorusBucketNoise::Coefficients bucketNoise {};
        std::array<BlepEvent, maximumBlepEvents> pastBlepEvents {};
        int pastBlepEventCount { 0 };

        void reset(std::uint32_t seed) noexcept;
        void resetAudioRateSupport() noexcept;
        void ageBlepEvents() noexcept;
        void rememberBlepEvent(float jump, double ageInSamples) noexcept;
        [[nodiscard]] double deterministicBlepCorrection(
            double clockIncrement, float noiseScale = 0.0f,
            const ClockTrajectory* trajectory = nullptr) const noexcept;
        // Full Chorus supplies a continuous clock trajectory. Fixed-clock
        // callers retain their exact former event times and RNG chronology.
        [[nodiscard]] float processClockedCore(
            float limitedInput, double clockHz, float sampleRate,
            float noiseScale,
            const InputCaptureInterval* capture = nullptr,
            bool recoverHeldOutput = false,
            const ClockTrajectory* trajectory = nullptr) noexcept;
        // `limitedInput` has already been through the shared input support
        // chain -- see `Chorus::advanceInputSupport`.
        float process(float limitedInput, double clockHz, float sampleRate,
                      const SupportChain::ExactTransition& outputTransition,
                      float noiseScale, bool useBlep = true,
                      const InputCaptureInterval* capture = nullptr,
                      const ClockTrajectory* trajectory = nullptr) noexcept;
    };

    // Both wet branches take the same node through the same input support
    // network: two Sallen-Key sections, the wet-only coupling high-pass and
    // the passive pole beside the MN3009 input. The model gives the two
    // branches' parts identical values, and both lines' support state is
    // zeroed identically by every reset, so the two chains produced the same
    // float for the life of the plug-in -- the chain was simply advanced twice
    // on the same operands. It is advanced once, here.
    //
    // This is exactly as physical as the duplicate was, and no more: it says
    // the two networks are modelled as identical, which they are. Give either
    // branch's parts their own tolerance -- a per-line Unit Character spread,
    // say -- and this has to be split back into the two lines first.
    struct InputSupport
    {
        // Coupled TPT carries use the solve's double precision so a held DC
        // input cannot park a float-rounding remainder at the wet BBD node.
        double couplingState { 0.0 };
        double passiveState { 0.0 };
        BiquadState antiAliasFirst {};
        BiquadState antiAliasSecond {};
        std::array<double, 6> exactState {};
        SupportChain::NonlinearState nonlinear {};
        double exactPrevious { 0.0 };
        double exactPrevious2 { 0.0 };
        double exactPrevious3 { 0.0 };
        InputCaptureInterval captureInterval {};

        void reset() noexcept;
    };

    [[nodiscard]] float advanceInputSupport(
        float input, bool prepareCapture = true) noexcept;

    Line lineA_ {};
    Line lineB_ {};
    InputSupport inputSupport_ {};
    float sampleRate_ { 48000.0f };
    float inverseSampleRate_ { 1.0f / 48000.0f };
    // 1 - exp(-inverseSampleRate_ / wetMuteTimeConstantSeconds): the per-sample
    // wet-mute glide coefficient. It depends only on the sample rate, so
    // prepare() solves it once instead of process() calling std::exp on every
    // internal sample. The default matches the 48 kHz default above and is
    // overwritten by the first prepare() call in normal use.
    float wetMuteGlide_ { 0.004157998f };
    // Double precision keeps the sub-hertz free-running phase smooth at the
    // engine's highest internal rates and over long sessions.
    double lfoPhase_ { 0.0 };
    SupportChain support_ {};
    std::array<SupportChain, 3> preparedSupport_ {};
    std::array<float, 3> preparedSupportRates_ {};
    bool supportRatesPrepared_ { false };
    ChorusSupportProfile supportProfile_ { ChorusSupportProfile::IdealFollowers };
    bool supportProfilePrepared_ { false };
    // Regression seam: Engine quality changes must only select these prepared
    // values, never rebuild matrix transitions on the audio callback.
    std::uint64_t supportBuildCount_ { 0 };
    float wetGain_ { 0.0f };
    float rateHz_ { 0.0f };
    float centreDelay_ { 0.0032f };
    float sweep_ { 0.0f };
    // hissClockReference() for the centre/sweep it was last computed at.
    float hissReferenceCentre_ { -1.0f };
    float hissReferenceSweep_ { -1.0f };
    double hissReference_ { 1.0 };
    // K * (cellPairs / centre)^(m/2), K^2 = centre^(m+1) / E[d^(m+1)] over a
    // delay d uniform across centre +/- sweep: the noise power (density
    // proportional to d^(m+1)) then averages over the sweep to what the
    // iid draw (proportional to d) gives.
    double hissClockReference() noexcept;
    // The C28/C25 coupling high-pass applied to each line's clock
    // feedthrough level; the line output it rides on is already coupled.
    struct ClockFeedthrough
    {
        double input { 0.0 };
        double output { 0.0 };
        bool primed { false };
        float step(double level, double pole) noexcept
        {
            if (!primed)
            {
                input = level;
                primed = true;
            }
            output = protocodus::dsp::math::FlushTiny(pole * (output + level - input));
            input = level;
            return static_cast<float>(output);
        }
        float relax(double pole) noexcept
        {
            primed = false;
            output = protocodus::dsp::math::FlushTiny(output * pole);
            return static_cast<float>(output);
        }
    };
    ClockFeedthrough feedthroughA_ {}, feedthroughB_ {};
    float feedthroughRate_ { 0.0f };
    double feedthroughPole_ { 0.0 };
    // Set while the settled-bypass path skips the muted lines; the next
    // engaged process() rebuilds the wet path from silence before use.
    bool wetPathFlushPending_ { false };
    // The per-line structs retain the last mix; only their clock-dependent
    // A-weighted scale changes while these source controls stay fixed.
    bool bucketNoiseCoefficientsValid_ { false };
    float bucketNoiseTransferFraction_ {};
    const std::array<double, noiseMomentIntervals + 1>* noiseCosineMoments_ { nullptr };
    // Bypass mutes the wet return but retains the last-selected I/II noise
    // profile, matching the clock-program behaviour this model already had.
    ChorusMode runningMode_ { ChorusMode::One };
    ChorusMode hardwareModeSelection_ { ChorusMode::Off };
    // Whether the glided settings have a starting point yet.
    bool primed_ { false };
    // The wet-mute drive's physical capacitor coordinates and Tr4's state;
    // its prepared numerical transitions live in the cached support chain.
    double muteDriveNodeVolts_ { 15.0 };
    double muteDriveHoldVolts_ { 0.0 };
    bool muteDriveMuted_ { true };
    bool muteDriveEnabled_ { false };
    bool finiteMuteDriveEnabled_ { false };
    bool finiteTr5DriveEnabled_ { false };
    double muteGateVolts_ { -14.4 };
    // The same gate before its clamp at the channel: D4/D5's limit.
    double muteGateDriveVolts_ { -14.4 };
    double wetInputConductanceRatio_ { 0.0 };
    double wetTransitionRatio_ { -1.0 };
    double wetTransitionReadoutRatio_ { -1.0 };
    bool wetGateCacheValid_ { false };
    double wetGateCacheHoldVolts_ {};
    bool wetGateCacheFiniteMute_ { false };
    SupportChain::ExactTransition wetTransition_ {};
    double clockMuteVolts_ { -15.0 };
    bool clockMuteEnabled_ { false };
    bool clocksStopped_ { false };
    // advanceClockMuteDrive is a pure function of the three capacitor
    // voltages, the command, the two drive flags and the support chain. Once
    // an interval leaves all three voltages bit for bit where they were, the
    // same inputs recur every interval until something changes; this records
    // that fixed point and the outputs it produced. Cleared with the chain.
    struct ClockMuteFixedPoint
    {
        bool valid { false }, commandMute { false }, finiteTr5 { false }, finiteMute { false };
        double node {}, hold {}, clock {};
        double gateDrive {}, gate {}, conductanceRatio {};
        bool muted { false }, stopped { false };
    } clockMuteFixedPoint_ {};
    // Per-line insertion gains at the last calibration they were solved for.
    float lineGainA_ { 1.0f };
    float lineGainB_ { 1.0f };
    float lineGainCalibration_ { 0.0f };
    bool lineGainMeasured_ { false };
    // Per-line clock timing at the last calibration it was solved for.
    LineTimingScale lineTiming_ {};
    float lineTimingCalibration_ { 0.0f };
    bool lineTimingClockSources_ { false };
    bool lineTimingInverter_ { false };
    // IC6's per-output leg gains at the last calibration they were solved
    // for.
    SummerLegScale summerLegs_ {};
    float summerLegCalibration_ { 0.0f };
    bool summerLegSpread_ { false };
    void updateSummerLegs(float calibration, bool spread) noexcept;
    float bucketNoiseTransferCorrelation_ {};
};

} // namespace youknow
