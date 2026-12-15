#pragma once

#include "YouKnowOtaShotNoise.h"
#include "YouKnowBa662Noise.h"
#include "YouKnowCommonVcaControlNoise.h"
#include "YouKnowEvidenceVca.h"

#include "YouKnowChorus.h"
#include "YouKnowCoupledMixer.h"
#include "YouKnowSubLevel.h"
#include "YouKnowNoiseCalibration.h"
#include "YouKnowNoiseC41.h"
#include "YouKnowVoiceVcaAntialias.h"
#include "YouKnowVoiceRateIsland.h"
#include "YouKnowVcaControlReconstruction.h"
#include "YouKnowCutoffReconstruction.h"
#include "YouKnowOutputSummerAntialias.h"
#include "YouKnowChorusRateIsland.h"
#include "YouKnowHighPassSwitch.h"
#include "YouKnowPwmControl.h"
#include "YouKnowOutputJack.h"
#include "YouKnowOutputNetwork.h"
#include "YouKnowHeadphoneOutput.h"
#include "YouKnowControlDac.h"
#include "YouKnowFirmwareTrace.h"
#include "YouKnowFirmwareSerialTrace.h"
#include "YouKnowDcoTemperature.h"
#include "YouKnowDcoComponents.h"
#include "YouKnowVoiceResidualEstimates.h"
#include "YouKnowEnvelopeHold.h"
#include "YouKnowDcoReset.h"
#include "YouKnowOriginalPerformance.h"

#include "ProtocodusDSP/Filters/DelayLine.h"
#include "ProtocodusDSP/Math/Random.h"
#include "ProtocodusDSP/Oversampling/LinearPhaseHalfband.h"

#include <array>
#include "YouKnowCompatibility.h"
#include <cstddef>
#include <cstdint>

// Portable Double2 vector types in YouKnowCompatibility.h work on native
// ARM64, x86_64 and Reason Rack Extension phdsp64 (8-byte alignment cap).
#if defined(YOUKNOW_HAS_DOUBLE2_SIMD) \
    || (!defined(YOUKNOW_EMBEDDED_TARGET) \
        && ((defined(__aarch64__) && defined(__ARM_NEON)) \
            || (defined(__x86_64__) && defined(__SSE2__))))
#define YOUKNOW_HAS_VCF_PAIR_SIMD 1
#endif

namespace youknow
{
class VcaControlCircuit;

// Panel switch positions. Every enumerator is a physical detent on the
// modelled front panel, so the order is the panel order and the integer value
// is what the plug-in parameter stores.
enum class DcoRange { Sixteen, Eight, Four };
// The pulse-width source switch has two positions on this instrument, not the
// three some of its siblings carry.
enum class PwmSource { Lfo, Manual };
enum class HighPassMode { Boost, One, Two, Three };
enum class EnvPolarity { Normal, Inverted };
enum class VcaMode { Envelope, Gate };
// Which reading of the resonance input-compensation bracket the voice applies.
// Reconstruction is the shipped floor; Drawn is Roland's own sibling JUNO-6/60
// value; Legacy is the former underived coefficient, for A/B renders only.
enum class ResonanceCompensationShape { Reconstruction, Drawn, Legacy };
enum class KeyMode { Poly1, Poly2, Unison };
// Published ordinals are stored by session state and must not move. PolyZoned
// is appended rather than folded into ZonedHermite so a session saved on Fast
// keeps reproducing the table-Hermite kernel bit for bit; the polynomial rung
// replaces the fine-table lookup with an inner-zone odd polynomial
// (|x| < 1 covers 95..99.8% of the arguments real patches produce, max
// transfer error 5.08e-6 against libm) and batches the four stage
// nonlinearities per right-hand-side evaluation.
enum class VcfTanhMode { Exact = 0, ZonedHermite = 1, PolyZoned = 2 };
enum class VcfFastEarlyMode { Hermite = 0, Cubic = 1 };
// Which explicit Runge-Kutta tableau advances the four OTA capacitor states
// over one internal interval. Numerical kernel only: every rung integrates the
// same continuous circuit equations, with the same controls at the same
// abscissae, and differs only in truncation error and cost.
//
// `MersonHalfSteps` is the established reference and this struct's own default,
// so the JUCE-free tools and every frozen fingerprint and work-counter contract
// keep testing it. It is not what a plug-in instance starts on: after the blind
// A/B set returned no audible difference between rungs, the host layer ships
// `Rk4Single`. See PluginProcessor's `vcfSolverDefaultChoice`. The two cheaper
// rungs exist because the fixed two-half-step Merson pair spends
// ten right-hand-side evaluations per card per internal sample where the step
// sizes musical settings actually produce need far fewer; see
// Docs/decisions.md for the measured error and CPU of each.
//
// Every rung's abscissae are a subset of `OtaCascade::controlNodePositions`,
// so none of them moves a control node, changes the hold trajectory the
// converter writes produce, or needs a second reconstruction grid.
enum class VcfSolverMode
{
    // Two half-interval five-stage Merson steps: ten evaluations. Unchanged.
    MersonHalfSteps = 0,
    // Two half-interval classic four-stage RK4 steps: eight evaluations. Same
    // fourth order and the same half-interval step size as the default, so it
    // is the rung that lowers cost without changing the order of the method.
    Rk4HalfSteps = 1,
    // One full-interval classic RK4 step: four evaluations, escalating to the
    // half-step pair -- and to Merson beyond that -- on the intervals where
    // one step is not admissible. This is the ladder's cheapest rung. A
    // three-stage Kutta step was measured beside it and rejected: it saves one further evaluation and costs
    // 30-45 dB of solve accuracy, reaching -64.7 dB relative error at an
    // ordinary 1 kHz / resonant / 1x operating point where this rung holds
    // -97.5 dB, and it loses the self-oscillating limit cycle outright.
    Rk4Single = 2
};

// Local rate of the two numerical rate islands at ordinary host rates: the
// voice filter, C59 and voice amplifier inside the voice VCA reconstruction
// FIR (VoiceVcaAntialias and its voice-filter island), and the chorus with
// IC6's output clip inside the output-stage island (ChorusRateIsland). Max is
// those FIRs' own grid: at least 176.4 kHz at every supported rate, four times
// a 44.1/48 kHz internal grid. Normal halves both local factors, keeping at
// least 88.2 kHz: 2x there, and the direct law once the internal grid itself
// reaches 88.2 kHz. Where a factor stays above one its FIR keeps the fixed
// 48-sample delay; where Normal reaches the direct law the latency pad
// supplies that delay, so the reported and delivered latency are unchanged.
// Numerical cost and accuracy selector only: every circuit value, control law
// and noise density is the same. What Normal gives up is bounded by its local
// Nyquist: the open-filter pole cap (0.45 of the local rate, 43.2 kHz against
// 86.4 kHz on a 48 kHz grid), the chorus support filters' bilinear warping,
// and the band in which nonlinear products are removed rather than folded.
// Normal also rests an idle physical card's island: the card's output is not
// summed, so its filter and C59 run one internal-grid step per sample, as on
// the direct path, until a note wakes the island from that tracked state.
// Published ordinals are stored by session state.
enum class CircuitRate { Max = 0, Normal = 1 };

// The assign mode latched by the two momentary POLY buttons. A single press
// selects that mode; pressing both selects Solo Unison. Firmware never leaves
// both lamps off. `false, false` is accepted only as a compatibility input and
// canonicalises to the power-on Poly 1 state.
[[nodiscard]] constexpr KeyMode keyModeFor(bool poly1, bool poly2) noexcept
{
    if (poly1 && poly2)
        return KeyMode::Unison;
    if (poly2)
        return KeyMode::Poly2;
    return KeyMode::Poly1;
}

[[nodiscard]] constexpr bool poly1Engaged(KeyMode mode) noexcept
{
    return mode == KeyMode::Poly1 || mode == KeyMode::Unison;
}

[[nodiscard]] constexpr bool poly2Engaged(KeyMode mode) noexcept
{
    return mode == KeyMode::Poly2 || mode == KeyMode::Unison;
}

struct EngineParameters
{
    // Panel travel is 0..1 throughout: the engine maps each slider through the
    // modelled hardware law rather than storing pre-cooked seconds or hertz.

    // --- LFO ---------------------------------------------------------------
    float lfoRate { 0.42f };
    // Rack tempo-sync extension: zero preserves the original firmware rate;
    // a positive value clocks the same scanned triangle in cycles per second.
    float lfoSyncRateHz { 0.0f };
    // Negative keeps the firmware delay. Zero is immediate full depth;
    // positive seconds set both the hold duration and following linear fade.
    float lfoSyncDelaySeconds { -1.0f };
    // Hosts may combine their global +/-100-cent preference with the panel
    // +/-50-cent trim. The instrument's native panel retains its own range.
    bool allowHostMasterTuneExtension { false };
    float lfoDelay { 0.0f };

    // --- DCO ---------------------------------------------------------------
    float dcoLfoDepth { 0.0f };
    float pwmDepth { 0.30f };
    PwmSource pwmSource { PwmSource::Manual };
    DcoRange range { DcoRange::Eight };
    bool sawEnabled { true };
    bool pulseEnabled { false };
    float subLevel { 0.0f };
    float noiseLevel { 0.0f };

    // --- HPF ---------------------------------------------------------------
    HighPassMode highPass { HighPassMode::One };

    // --- VCF ---------------------------------------------------------------
    float cutoff { 0.62f };
    float resonance { 0.10f };
    EnvPolarity envPolarity { EnvPolarity::Normal };
    float envDepth { 0.35f };
    float vcfLfoDepth { 0.0f };
    float keyFollow { 0.50f };

    // --- VCA ---------------------------------------------------------------
    VcaMode vcaMode { VcaMode::Envelope };
    float vcaLevel { 0.80f };

    // --- ENV ---------------------------------------------------------------
    float attack { 0.0f };
    float decay { 0.45f };
    float sustain { 0.70f };
    float release { 0.30f };

    // --- CHORUS ------------------------------------------------------------
    ChorusMode chorus { ChorusMode::Off };

    // --- Performance controls ---------------------------------------------
    KeyMode keyMode { KeyMode::Poly1 };
    float portamento { 0.0f };
    int keyTranspose { 0 };
    float benderDcoDepth { 0.30f };
    float benderVcfDepth { 0.0f };
    // Depth of the vibrato the lever's forward axis applies. The lever's
    // position arrives separately, as the modulation controller.
    float benderLfoDepth { 0.0f };
    float masterTuneCents { 0.0f };
    float volume { 0.80f };

    // --- Controls the modelled hardware does not have ----------------------
    // Preset loudness calibration at the final digital output only. This does
    // not change the drive, noise, saturation or diagnostics of any circuit.
    float outputTrimDb { 0.0f };
    // Velocity zero and six voices are structurally hardware-aligned. Chorus
    // Chorus Noise retains its session-compatible default; 1 uses the
    // conservative 0.200 mVrms product normalization named beside the MN3009
    // part-output maximum. The reported approximate II-I lift is preserved;
    // installed-unit PSD, stereo correlation and parasitic layers remain
    // OQ-03 rather than a fully calibrated level.
    float velocityDepth { 0.0f };  // The hardware ignores MIDI velocity.
    float aftertouchVcfDepth { 0.0f };
    float aftertouchVcaDepth { 0.0f };
    float aftertouchLfoDepth { 0.0f };
    float velocityVcfDepth { 0.0f };
    float velocityPwmDepth { 0.0f };
    bool unisonSync { false };
    float unisonSpread { 0.0f };
    bool chorusMono { false };
    // Exposed to the host as Unit Character: one master over every modelled
    // component tolerance, trimmer residual, thermal wander and optional
    // circuit non-linearity -- the IR3109 stage offsets and integrating-
    // capacitor spread, the resonance BA662's input offset, the chorus clock
    // law, the spatial thermal gradient, the optional C14 voltage-dependence
    // candidate and the VCF Early effect.
    // Every optional physical-circuit mechanism answers to this one control.
    //
    // Mechanisms the *nominal* circuit has are deliberately not on it: the
    // output summer's provisional loaded-swing bound and the passive mixer's
    // resistor loading apply at every setting, because a freshly calibrated
    // instrument has them too.
    //
    // Zero is the calibrated nominal model -- no spread, no drift, none of the
    // optional non-linear shapes leaning in -- and one selects the declared
    // full-character reference. Neither end is a claim that any real instrument
    // sits exactly there (no qualifying post-calibration residual data exists
    // to describe a real population, OQ-10). The shipped default is 1.0.
    //
    // Bounded at 2. Every mechanism is written as
    // nominal + (physical - nominal) * calibration, which interpolates only on
    // [0, 1]; beyond that it extrapolates without limit, and several mechanisms
    // pass through zero and change sign. Values up to 2 still exaggerate while
    // every blend stays on the same side of its nominal value.
    float calibration { 1.0f };
    // Bound for the affine blends above; see the note on `calibration`.
    static constexpr float calibrationCeiling = 2.0f;
    float chorusNoise { Chorus::defaultNoiseScale };
    // Not serialised: multiplies Chorus Noise at the chorus, after its 0..1
    // clamp, so the panel keeps its range. Nominal preserves the reference.
    ChorusNoiseCalibrationProfile chorusNoiseCalibrationProfile {
        ChorusNoiseCalibrationProfile::Nominal };
    // Comparison-only, not serialised: a linear scale on the shared Tr21
    // noise rail for measurement/audition candidates (OQ-16). The 0..4
    // sanitizer is a comparison guard, not a manufacturer tolerance. 1.0
    // preserves the chosen profile; Nominal preserves the raw reference
    // reading, and the product selects CoreBandTp8.
    float mainNoiseLevelScale { 1.0f };
    MainNoiseCalibrationProfile mainNoiseCalibrationProfile {
        MainNoiseCalibrationProfile::Nominal };
    int polyphony { 6 };           // 6 is the hardware voice count.
    // Exact preserves the established always-running sound and state.
    // ZonedHermite and PolyZoned trade bounded kernel error for lower VCF CPU
    // use and also enable the documented inactive-card and Chorus-Off skips.
    VcfTanhMode vcfTanhMode { VcfTanhMode::Exact };
    // Numerical kernel only, and independent of the tanh choice above: which
    // Runge-Kutta tableau advances the capacitor states. MersonHalfSteps
    // preserves the established sound and state bit for bit.
    VcfSolverMode vcfSolverMode { VcfSolverMode::MersonHalfSteps };

    // --- Optional physical-circuit mechanisms --------------------------------
    // Each is a card dispersion or an inherent non-linearity that the
    // calibrated nominal model does not carry. Mechanisms that turned out to
    // be unreachable, mis-attributed or contradicted by an anchored claim have
    // been removed rather than left switchable; see the modelling notes.
    bool enableVcfStageOffsets { true };
    // On by default: the resonance BA662's own input offset rides its control
    // current into stage one, so a RES change moves the loop's DC operating
    // point (see VoiceCard::resonanceOtaOffset). Scaled by Unit Character
    // like the stage offsets; false retains the offset-free loop solely for
    // controlled A/B renders.
    bool enableResonanceOtaOffset { true };
    // Named same-part estimate: use a 250 uV signed span for the resonance
    // BA662A instead of the older voiced 1.5 mV BA6110-family span. Open Music
    // Labs measured two originals at 30/250 uV; this deliberately does not
    // claim a population bound or a measured 80017A distribution. The draw
    // and Character scaling are unchanged; IR3109 stage offsets are separate.
    // https://synthcube.com/open-music-labs-ba662-ota-clone/
    // AS662D (sibling) lists 250/700 uV grades at 5 uA and up to 1 mV change
    // over 5..500 uA; that unknown original current dependence is not fitted.
    // https://www.alfatriode.lv/eng/sc/AS662D.pdf
    bool useBa662AResonanceOffsetEstimate { false };
    bool enableOpAmpSlewLimiting { true };
    bool enableVcfEarlyEffect { true };
    bool enableSpatialThermalGradient { true };
    // On by default: Pulse Off drives the MC5534A comparator high; it does not
    // disconnect a mixer leg. Keep that pinned DC on the WAVE node and let the
    // existing C56/C50 coupling capacitor remove it. False retains the former
    // hard-zero gate solely for controlled A/B renders.
    bool enablePulseOffWaveNodeCoupling { true };
    // Product-selected WAVE-node origin: the p.9 MC5534A drawing sends its
    // 0..+12 V ramp through a passive leg, without subtracting the midpoint.
    // Restore the +sawMixVolts origin ahead of C56 when SAW is on. Settled AC
    // is unchanged; SAW switching moves the capacitor's stored charge. The
    // existing ideal-zero SAW-off clamp and voiced mixer scale remain priors;
    // installed diode residual and WAVE bias are not identified. An explicit
    // CoupledSubMixer calibration owns its DC mapping and retains its centred
    // source contract. False preserves the frozen raw reference.
    bool enableSawUnipolarNodeCoupling { false };
    // On by default: the sub reaches the WAVE node as the half-cycle current
    // its R102/R101/D6 leg passes from the SUB LEVEL rail, so its mean rides
    // on the node and C56/C50 remove it. Its separately selected diode law
    // acts on the held rail before both the AC and mean terms. False
    // retains the former zero-mean bipolar square solely for controlled A/B
    // renders.
    bool enableSubHalfWaveNodeCoupling { true };
    // On by default: the voice VCA is a bare BA662 differential pair, so its
    // output follows I_tail * tanh(V_d / 2 V_t) rather than a linear multiply,
    // driven as hard as Roland's own trims say through the sibling JUNO-6/60
    // drawing's 47 kOhm load (see VoiceVcaSignalLaw). False retains the former
    // linear signal law solely for controlled A/B renders; the separately
    // selected thermal gain still applies to that linear path.
    bool enableVoiceVcaSignalSaturation { true };
    // Product-selected local oversampling of the existing BA662 pair and
    // envelope multiply. Raw reference retains the direct sampled law.
    // FIR group delay is included in the reported/padded engine latency.
    bool enableVoiceVcaAntialias { false };
    // Reconstruct the selected thermal C58/Tr20 current at local FIR times
    // from its physical derivatives, including fractional converter writes.
    // Endpoints, service gain and the stored VCA LEVEL law remain unchanged.
    bool enableVoiceVcaControlReconstruction { false };
    // Diagnostic numerical candidates; raw reference retains its existing path.
    bool enableCoupledMixerBandlimitedSwitch { false };
    // On by default: the p.19 VCA GAIN adjustment turns the same bank-3
    // 4.8 Vp-p filter sine into 6 Vp-p at TP8. The pair's unity-normalized
    // shape is not that physical gain. Restore the fixed service gain after
    // the pair/control multiply, before the voice summer and chorus drive.
    // A reciprocal scalar at the final digital boundary preserves ordinary
    // output loudness; it never reduces the drive into a physical circuit.
    // The existing outputLevelPolicyDb remains unchanged. This normalization
    // also refers downstream circuit noise to the revised digital boundary.
    // False retains the former uncalibrated unity gain for controlled A/Bs.
    bool enableVoiceVcaServiceGain { true };
    // Hold the service input trim fixed as the BA662 warms: apply T_ref/T to
    // its differential input, changing both small-signal gain and distortion.
    // Tr20's current is fixed unless enableVoiceVcaJunctionTemperature is
    // also selected; this switch governs the signal pair only.
    // False retains the former fixed-temperature VCA for diagnostic renders.
    bool enableVoiceVcaTemperature { true };
    // C58 and Tr20 form one loaded control circuit. Its time constant tends
    // to 1ms as Tr20 closes and to (10k||22k)*0.1uF at high current. Retains
    // the same DC junction calibration; false is the former fixed-RC A/B.
    bool enableCoupledVoiceVcaControl { true };
    // Optional same-listed 25C Tr20 transistor prior, replacing the voiced
    // 150mV knee together with C58 loading and the fixed service input trim.
    // This is a conditional nominal circuit, not an original BA662 fit.
    bool enableEvidenceVcaCalibration { false };
    // Extend that same named Tr20 specimen with Toshiba's conservative
    // -1.6mV/C Vbe shift. Current and C58 load move together while the warm
    // service trim stays fixed; the BA662's T_service/T factor remains separate.
    // Installed junction/reference temperature coefficients are unmeasured.
    // False preserves the fixed-25C control law for review A/Bs.
    bool enableVoiceVcaJunctionTemperature { false };
    // On by default: Tr21/C42 feed the BA662 level OTA, whose output is then
    // loaded by C41/R79. Putting the scanned NOISE control before that output
    // pole lets C41 discharge while muted and recharge when the level returns.
    // Coarse grids that cannot resolve its 33 us memory collapse it safely.
    // False retains the former post-C41 scalar solely for controlled A/Bs.
    bool enableNoiseLevelBeforeC41 { true };
    // Product-selected magnitude realization of the same C41/R79 source
    // pole. Its stored voltage retains the positive physical 33us RC decay;
    // source interpolation/phase is approximate. Raw fixtures retain TPT.
    bool enableMainNoiseMagnitudePole { false };
    // On by default: the scanned NOISE hold reaches IC14's control pin through
    // Tr22's grounded-base stage (R115 + VR32 in series, R114 2.2 MOhm to
    // -15 V, module board p. 13), so the level is zero below one junction
    // drop plus the R114 pull-down and linear above it; the full-level
    // endpoint is unchanged. See CircuitDerivedNoiseLevelProfile. False
    // retains the former linear-from-zero law solely for controlled A/B
    // renders.
    bool useCircuitDerivedNoiseLevelShape { true };
    // Product-selected nominal Tr22 exponential junction, including R114's
    // loading. The raw reference retains the hard-junction approximation.
    // Both share the existing full-level calibration and nominal VR32 end.
    bool enableNoiseLevelSoftJunction { false };
    // On by default: the live I+II extension collapses the two wet returns to
    // their arithmetic mid, matching an original-unit owner's remembered
    // narrow/near-mono result while preserving the ordinary I/II topology.
    // False retains the former anti-phase stereo I+II path for controlled A/Bs.
    bool enableNarrowOneTwoChorus { true };
    // On by default: the chorus button reaches the wet-return JFETs through
    // the drawn Tr5/C16/R48/C13/Tr4 drive (see Chorus::muteDrive*), so the
    // wet return mutes about 80.2 ms after CHORUS goes off and returns about
    // 120.6 ms after it comes on (without the optional clock-mute circuit).
    // False switches at the command, as before.
    bool enableChorusMuteDrive { true };
    // Comparison circuit: include C15's loading of C16 through D3/R41/R47
    // and the delayed Tr23/Tr28 BBD-clock clamps. The existing 0.6 V ideal-
    // junction prior is reused; installed switching thresholds and capacitor
    // tolerances have not been measured. The product selects this nominal
    // circuit after the nodal/state and bounded cost audits; raw reference
    // fixtures retain the two-node drive and free-running clocks.
    bool enableChorusClockMuteCircuit { false };
    // Named same-listed-part finite Tr4/JFET priors; raw keeps the binary
    // junction comparison. Product selects continuous wet conductance.
    // Selecting this also requires the complete clock-mute circuit KCL;
    // the legacy passive two-node drive has no base-clamp current balance.
    bool enableChorusFiniteMuteDrive { false };
    // Finite R45/R44 base current also bounds Tr5's initial C16 sink. Uses
    // the same listed 2SC1815 beta=150/0.6 V priors as the finite Tr4 model;
    // raw comparison retains its ideal collector drive. This selects the
    // complete three-capacitor circuit whenever enableChorusMuteDrive is on.
    bool enableChorusFiniteTr5Drive { false };
    // Comparison-only: which of OQ-01's Mode I timing candidates the chorus
    // runs on (Chorus::settingsFor). Shipping is the default and the only one
    // a product build selects. The engine still uses its ordinary gains,
    // noise, mute circuit and other chorus modes whichever is chosen. Not a
    // host parameter and not a saved factory setting.
    ChorusTimingProfile chorusTimingProfile { ChorusTimingProfile::Shipping };
    // Effective output-packet transfer/storage covariance family. Source
    // strengths and weakened correlation are explicit internal research
    // inputs, not host parameters or inferred microscopic BBD constants.
    // One existing A-weighted noise budget is redistributed, never added.
    bool enableChorusCorrelatedNoise { false };
    float chorusNoiseTransferFraction { 0.0f };
    float chorusNoiseTransferCorrelation { 1.0f };
    // On by default: uses CircuitDerivedResonanceProfile's
    // linear-above-onset byte-to-loop-gain shape (drawn control chain plus
    // BA662-family linear gm, 2026-08-20) instead of the voiced quadratic-then-
    // linear panel curve. Same anchored endpoint, same compensation and
    // frequency correction; only the shape between the ends changes. False
    // retains the legacy voiced curve for comparisons. OQ-09's measured
    // family still owns the final calibration; the physical topology is the
    // stronger prior in its absence.
    bool useCircuitDerivedResonanceShape { true };
    // Product-selected Tr18 exponential junction. The raw reference keeps
    // its hard 0.6-V onset; both retain exact RES zero and service maximum.
    bool enableResonanceSoftJunction { false };
    // FREQ/WIDTH are fixed trimmers adjusted at the service self-oscillation
    // amplitude. Keep that pole calibration when RES changes instead of
    // dynamically cancelling the
    // cascade's amplitude-dependent pitch droop. False restores the previous
    // dynamic correction for comparisons. Not serialised.
    bool useFixedVcfServiceFrequencyTrim { true };
    // Fixed-slot FREQ/WIDTH/current-ceiling comparison coordinates from the
    // six-card 192kHz sweep of serviced #439522 (Borish replacement cards).
    // Fit at Unit Character zero; also selects the existing measured DAC
    // carry steps independently of Character. Not serialised.
    bool useServiced439522VcfCalibration { false };
    // Optional original hybrid/service nominal FREQ/WIDTH curve instead of
    // the Borish replacement-card coordinates above. It retains the service
    // anchors and declared current-knee prior; no original sweep is claimed.
    bool useOriginalCardVcfCalibration { false };
    // Which reading of the resonance input-compensation bracket the voice
    // applies. Both derivable readings put the coefficient between 0.2751 and
    // 0.3078; the shipped default is that bracket's floor, and Legacy restores
    // the former underived 0.2296 bit-exactly for controlled A/B renders. Not
    // serialised, like the rest of this family.
    ResonanceCompensationShape resonanceCompensationShape {
        ResonanceCompensationShape::Reconstruction };
    // On by default: the common uPC1252H2's NEC-typical -94 dBV output noise
    // (installed test-circuit conditions) joins the bus ahead of the chorus
    // split as a flat floor; comparison-only switch. Scaled by Unit Character
    // exactly like the resistor floors -- the exact-silence endpoint at 0 is
    // product policy, not a statement that the floor is a tolerance.
    bool enableCommonVcaNoise { true };
    // External R30/R32/R31/R165 Johnson voltage noise modulates the shared
    // gain through NEC's control slope. Raw keeps this comparison off.
    bool enableCommonVcaControlNoise { false };
    // Product-selected support circuit: IC2b's R16 33k || C5 22p feedback
    // after the common VCA and before the dry/wet split (p.15). The matched
    // digital filter approximates its magnitude, not exact analogue phase.
    // False preserves the frozen raw reference. Not a host/tone parameter.
    bool enableCommonVcaOutputPole { false };
    // Product-selected magnitude realization of IC6's same sourced 3MHz /
    // noise-gain pole. The exponential compatibility filter loses this
    // above-Nyquist pole's small in-band roll-off at ordinary rates.
    // This retains approximate phase, as does OutputJackLowPass itself.
    bool enableOutputSummerMagnitudePole { false };
    // Local numerical reconstruction of IC6's existing clipping curve.
    // Product on/raw off; no revised swing, knee, SR or analogue pole.
    bool enableOutputSummerAntialias { false };
    // Extend the same48-sample output-summer island to the existing chorus.
    // Product numerical selector; raw stays bit-identical and high grids direct.
    bool enableChorusRateIsland { false };
    // Reconstruct the changing Tr11/12 wet-switch load within each chorus
    // interval; physical endpoint readout and settled gain are preserved.
    bool enableContinuousChorusMuteLoading { false };
    // Each chorus line's own Tr19/Tr24 clock current source, its R20J parts
    // drawn under Unit Character: the two lines' delays differ by what their
    // parts drew, around the selected pair timing. Product on, raw off.
    bool enableChorusClockSourceSpread { false };
    // IC2a's R9/R10 ratio, drawn the same way, sets line B's sweep against
    // line A's. Product on, raw off.
    bool enableChorusInverterSpread { false };
    // Tr11/Tr12 pass the wet signal through their full Shichman-Hodges
    // channel with the gate pinned by D4/D5, so mute and unmute act unevenly
    // on the two halves of the wave. Needs enableChorusFiniteMuteDrive.
    // Product on, raw off.
    bool enableChorusLargeSignalWetSwitch { false };
    // IC6's R70/R71/R72 and R67/R73/R74, drawn under Unit Character: each
    // output's dry and wet gain from its own untrimmed legs. Product on,
    // raw off.
    bool enableOutputSummerLegSpread { false };
    // Each wet line's hiss follows its own clock as measured on #439522's
    // original chorus board (Chorus::hissClockExponent). Product on, raw off.
    bool enableChorusClockDependentHiss { false };
    // Mode II's hiss at mode I's level, as measured on that board, in place
    // of the clone-reported 3.95 dB lift (Chorus::measuredModeTwoNoiseDeltaDb).
    // Product on, raw off.
    bool useMeasuredChorusModeHissLevels { false };
    // Each MN3009's clock-proportional output level through C28/C25, the
    // turnaround thump measured on that board (Chorus::clockFeedthroughPerHz).
    // Product on, raw off.
    bool enableChorusClockFeedthrough { false };
    // The two wet lines' relative level as measured on that board
    // (Chorus::measuredLineInsertionGainOffsetDb), in place of the
    // fixed-seed MN3009 insertion-gain draw. Product on, raw off.
    bool useMeasuredChorusLineBalance { false };
    // The HPF Boost's R18/R19 (IC4b's gain and C6's corner) and R24 return,
    // drawn under Unit Character. Acts on the literal C14/IC3/HPF network
    // (configureHighPassSwitch), which is the product's path. Product on,
    // raw off.
    bool enableHighPassBoostSpread { false };
    // Solve the existing VCF/C59/VCA circuit inside the already reported VCA
    // FIR boundary. Numerical accuracy selector; no new hardware parameter.
    bool enableVoiceFilterRateIsland { false };
    // Inside that island, factor the OTA collector-noise covariance at the
    // first local interval of each internal sample and reuse the factor for
    // that sample's remaining local intervals; every interval still draws its
    // own independent innovations. The covariance is a statistical density,
    // so its signal and control dependence is sampled on the internal grid
    // instead of at every local interval. Numerical cost selector, no new
    // hardware value. Product on, raw off.
    bool enableVoiceIslandFrameShotCovariance { false };
    // Product-selected bounded reconstruction of C61's settling cutoff
    // between converter writes inside the existing voice island. Numerical
    // interpolation only; raw references retain endpoint-linear controls.
    bool enableVcfSettlingReconstruction { false };
    // Product-selected IC6 loading: the delayed Tr11/12 gate opens its
    // 39k wet input, removing that branch's noise gain and Johnson source.
    // Raw references retain their always-connected amplifier convention.
    bool enableOutputSummerMuteLoading { false };
    // On by default: four independent 68k/560 Johnson sources enter their
    // own OTA differential nodes, after the input-compensation branch. The
    // resistance reads and sqrt(4kTR) law at the live card temperature fix
    // the density; the remaining
    // poles fix each source's different output spectrum. False retains the
    // former input-only voiced 20 uV seed for comparisons. Not serialised.
    bool enableCardJohnsonFloor { true };
    // Product-selected collector component of the declared bare OTA pairs:
    // four VCF stages, resonance return and voice VCA. Independent device
    // streams; no invented mirror/base/flicker excess or full-IC noise fit.
    bool enableOtaShotNoise { false };
    // Product-selected collector contribution of the identified BA662's
    // three output Wilson mirrors. Requires enableOtaShotNoise; raw remains
    // the former bare-pair floor. Does not infer the IR3109 mirror network.
    bool enableBa662OutputMirrorNoise { false };
    // Degenerated two-transistor BA662 tail mirror's collector/Johnson
    // contribution, steered by the pair drive. Requires enableOtaShotNoise.
    bool enableBa662TailMirrorNoise { false };
    // Engine-level aged-unit extension, exposed as the Aging host parameter
    // (2026-08-21, on request) and still defaulted off. Zero is
    // the freshly calibrated instrument every other mechanism describes; one
    // applies the single documented recalibration lead (2026-08-20 pass): a
    // unit re-trimmed after about four years whose undisturbed VCF trims had
    // drifted flat by up to about a quarter tone with one card near dead-on,
    // and whose noise trim had drifted 6 Vp-p against the 4 Vp-p spec
    // (+3.5 dB). Voiced, single-unit lineage, qualitative pattern only;
    // OQ-10's population data owns any promotion.
    float aging { 0.0f };
    // Jack-board setup, outside tone memory. High/open preserves the
    // historical render; selected/loaded paths solve the complete passive
    // network in OutputNetwork. A mono bus connects both jack nodes to one
    // receiver resistance. Zero load means open, not a short circuit.
    // PHONES is the separate stereo IC7 route, with LINE jacks unplugged.
    // A mono host averages its two channels; it never shorts the headphone jack.
    HeadphoneOutput::Route outputRoute { HeadphoneOutput::Route::Line };
    float headphoneLoadOhms { 32.0f }; // explicit electrical load per channel
    // IC7's original M5218L7MHz/2.2V/us typical component prior. Product on,
    // raw diagnostic off; not a stored tone/session parameter. LINE is independent.
    bool enableHeadphoneAmplifierDynamics { false };
    // IC7's original2uVrms/10Hz..30k/Rs1k, conservative source-deembedded
    // white-equivalent prior. Product on, rawdiagnostic off; not serialised.
    bool enableHeadphoneIntrinsicNoise { false };
    OutputNetwork::Selector outputSelector { OutputNetwork::Selector::High };
    float outputLoadOhms { 0.0f };
    // Added capacitance of each stereo cable/input, or the one mono cable.
    // 0pF preserves the existing output path. The instrument's internal
    // C21/C22 1nF remain in both paths and are not part of this setting.
    float outputCapacitancePf { 0.0f };
    bool outputMono { false };
    // Ignored by Exact. The opt-in cubic replaces only the small
    // Character/Early multiplier transfer in the Fast kernel.
    VcfFastEarlyMode vcfFastEarlyMode { VcfFastEarlyMode::Hermite };
    // Reference-unit diode onset/soft knee on the held SUB rail. False keeps
    // the former linear law for controlled baseline renders. The optional
    // fully coupled mixer handles its own diode and does not apply this twice.
    bool enableSubDiodeControl { true };
    // On by default: Tr19, the sub's switch transistor (a 2SC1815-Y/GR on
    // the p. 12 legend, base driven from MC5534A pin 13), leaves saturation
    // later than it enters it, so the half-cycle its collector spends high --
    // the one D6 conducts, the sub track's +1 state -- begins late by the
    // storage time (subSwitchStorageSeconds) and nothing delays its end. The
    // skew puts H2 = pi * t_s * f_sub on an otherwise even-free square. The
    // part class gives -100 dBc at the 16' bottom key (sub 16 Hz) and
    // -58 dBc at the 4' top key (2.1 kHz); the measured value gives -70 and
    // -28 dBc. False keeps the former instantaneous edge for controlled A/B
    // renders.
    bool enableSubStorageSkew { true };
    // Product selection: the skew runs at the identified unit's measured
    // subSwitchStorageMeasuredSeconds instead of the part-class
    // subSwitchStorageSeconds, which stays the raw reference.
    bool useMeasuredSubStorageSkew { false };
    // On by default: the resonance BA662's linear span at the node is the
    // same 2 Vt as the stages', through its own 100k/1.5k divider instead of
    // their 560/68560 one, and both OTAs are potted in the one 80017A at one
    // temperature. So the return's headroom (loopHeadroomVolts is its 25 C
    // value) warms with the stage headroom the card is solved with
    // (resonanceHeadroomFor). The stages already followed the warm-up clock;
    // a return frozen at 25 C compressed 5 % earlier than the stages on a
    // warm card, a state the physics does not have. Scaling both together
    // leaves the limit cycle's loop gain and droop invariant -- the
    // frequency-trim table stays exact -- and lets its amplitude grow with
    // the card's temperature, which the RES adjustment below is set
    // against. False keeps the 25 C return for controlled A/B renders.
    bool enableResonanceHeadroomTemperature { true };
    // On by default: Roland's ADJUSTMENT (Service Notes p. 19) sets each
    // card's RES trimmer for a 4.8 Vp-p self-oscillation at code 6272 after
    // at least ten minutes' warm-up, before FREQ and WIDTH. Each card's full
    // travel is therefore the loop gain that sustains 2.4 V peak with that
    // card's pole spread and headrooms at its settled temperature -- the
    // harmonic-balance evaluation the FREQ trim already runs -- as a ratio
    // to the nominal card's, so Unit Character 0 keeps maximumFeedback
    // exactly. The voiced post-trim residual (VoiceCard::resonanceError)
    // stays on top as the spread that survives the adjustment. False leaves
    // every card's full travel at maximumFeedback for controlled A/B renders.
    bool enableResonanceServiceTrim { true };
    // On in the product, off in the engine's reference configuration (see
    // the end of this note): between the scan's refreshes each 10 nF hold ramps at
    // the sum of its mux channel's off-leakage and its follower's input
    // bias -- Hitachi's 10 pA typical for the HD14051B, and TI's 25 C
    // typicals for the followers p. 13 names: 65 pA (TL08xC: IC16/19/20
    // '072 or 082' and IC17b '082') behind IC24's DCO and SUB holds, 30 pA
    // (TL064C: IC15/18 and IC21/22 '064') behind IC23's VCF, PWM and VCA
    // LEVEL holds and IC26's ENV, RES and NOISE holds. So a held control
    // sags 7.5 mV/s (DCO, SUB) or 4 mV/s (the rest) until its next write
    // 4.2 ms later, 0.013 or 0.007 of the 2.45 mV LSB, and the followers'
    // junction leakage doubles every 10 C of board temperature as TI
    // states, so a warm unit droops more. The direction is a stated
    // convention: the sheets give magnitudes only, and this engine takes
    // the current as leaving the hold (the envelope-hold circuit's sign),
    // so a held voltage falls. Applied on the drift cadence, in each hold's
    // own units (converterHoldDroopVoltsPerSecond). Off in the engine's
    // reference configuration, whose hold-exactness fingerprints pin ideal
    // holds (a written value stays put until the next write);
    // ProductFidelityProfile switches it on for the product, like the
    // serviced VCF calibration, and controlled A/B renders leave it off.
    bool enableConverterHoldDroop { false };
    // On by default: the regulated +/-15 V card rail carries what the
    // rectifier ripple leaves after IC2, the M5230L dual tracking regulator
    // whose sheet gives 68 dB typical ripple rejection at 120 Hz. p. 16's
    // 3300 uF reservoirs behind the 19 Vrms, 0.25 A secondary put a 0.63 Vpp
    // sawtooth on them at 60 Hz mains if the secondary is drawn at its
    // rating; the sawtooth's 120 Hz fundamental (peak 2/pi of its
    // half-swing, 0.20 V) arrives at the rail 68 dB down, 80 uV peak, and
    // moves the cutoff through the same voiced 35 counts/V the load droop
    // uses: 0.003 cents peak under Unit Character and exactly nothing at
    // zero. Sixty hertz because the identified reference unit's background
    // capture carries 120 Hz rail hum (mainsFrequencyHz). The rated
    // secondary current stands in for the unmeasured draw, the rejection is
    // a typical, and the sawtooth's harmonics get no published rejection
    // and are left out. False removes the ripple.
    bool enableRailRipple { true };

    // Hosts commonly present the same complete parameter snapshot on every
    // block. Value equality is the right test for that public control image:
    // equal switch/control positions have no new physical write for
    // setParameters() to perform, while a NaN cannot compare equal and therefore
    // still reaches sanitise().
    [[nodiscard]] constexpr bool operator==(const EngineParameters& other) const noexcept
    {
        return lfoRate == other.lfoRate
            && lfoSyncRateHz == other.lfoSyncRateHz
            && lfoSyncDelaySeconds == other.lfoSyncDelaySeconds
            && allowHostMasterTuneExtension == other.allowHostMasterTuneExtension
            && lfoDelay == other.lfoDelay
            && dcoLfoDepth == other.dcoLfoDepth
            && pwmDepth == other.pwmDepth
            && pwmSource == other.pwmSource
            && range == other.range
            && sawEnabled == other.sawEnabled
            && pulseEnabled == other.pulseEnabled
            && subLevel == other.subLevel
            && noiseLevel == other.noiseLevel
            && highPass == other.highPass
            && cutoff == other.cutoff
            && resonance == other.resonance
            && envPolarity == other.envPolarity
            && envDepth == other.envDepth
            && vcfLfoDepth == other.vcfLfoDepth
            && keyFollow == other.keyFollow
            && vcaMode == other.vcaMode
            && vcaLevel == other.vcaLevel
            && attack == other.attack
            && decay == other.decay
            && sustain == other.sustain
            && release == other.release
            && chorus == other.chorus
            && keyMode == other.keyMode
            && portamento == other.portamento
            && keyTranspose == other.keyTranspose
            && benderDcoDepth == other.benderDcoDepth
            && benderVcfDepth == other.benderVcfDepth
            && benderLfoDepth == other.benderLfoDepth
            && masterTuneCents == other.masterTuneCents
            && volume == other.volume
            && outputTrimDb == other.outputTrimDb
            && velocityDepth == other.velocityDepth
            && calibration == other.calibration
            && chorusNoise == other.chorusNoise
            && chorusNoiseCalibrationProfile == other.chorusNoiseCalibrationProfile
            && mainNoiseLevelScale == other.mainNoiseLevelScale
            && mainNoiseCalibrationProfile == other.mainNoiseCalibrationProfile
            && polyphony == other.polyphony
            && vcfTanhMode == other.vcfTanhMode
            && vcfSolverMode == other.vcfSolverMode
            && enableVcfStageOffsets == other.enableVcfStageOffsets
            && enableResonanceOtaOffset == other.enableResonanceOtaOffset
            && useBa662AResonanceOffsetEstimate == other.useBa662AResonanceOffsetEstimate
            && enableOpAmpSlewLimiting == other.enableOpAmpSlewLimiting
            && enableVcfEarlyEffect == other.enableVcfEarlyEffect
            && enableSpatialThermalGradient == other.enableSpatialThermalGradient
            && enablePulseOffWaveNodeCoupling == other.enablePulseOffWaveNodeCoupling
            && enableSawUnipolarNodeCoupling == other.enableSawUnipolarNodeCoupling
            && enableSubHalfWaveNodeCoupling == other.enableSubHalfWaveNodeCoupling
            && enableVoiceVcaSignalSaturation == other.enableVoiceVcaSignalSaturation
            && enableVoiceVcaAntialias == other.enableVoiceVcaAntialias
            && enableVoiceVcaControlReconstruction == other.enableVoiceVcaControlReconstruction
            && enableCoupledMixerBandlimitedSwitch == other.enableCoupledMixerBandlimitedSwitch
            && enableVoiceVcaServiceGain == other.enableVoiceVcaServiceGain
            && enableVoiceVcaTemperature == other.enableVoiceVcaTemperature
            && enableCoupledVoiceVcaControl == other.enableCoupledVoiceVcaControl
            && enableEvidenceVcaCalibration == other.enableEvidenceVcaCalibration
            && enableVoiceVcaJunctionTemperature == other.enableVoiceVcaJunctionTemperature
            && enableNoiseLevelBeforeC41 == other.enableNoiseLevelBeforeC41
            && enableMainNoiseMagnitudePole == other.enableMainNoiseMagnitudePole
            && useCircuitDerivedNoiseLevelShape == other.useCircuitDerivedNoiseLevelShape
            && enableNoiseLevelSoftJunction == other.enableNoiseLevelSoftJunction
            && enableNarrowOneTwoChorus == other.enableNarrowOneTwoChorus
            && enableChorusMuteDrive == other.enableChorusMuteDrive
            && enableChorusClockMuteCircuit == other.enableChorusClockMuteCircuit
            && enableChorusFiniteMuteDrive == other.enableChorusFiniteMuteDrive
            && enableChorusFiniteTr5Drive == other.enableChorusFiniteTr5Drive
            && chorusTimingProfile == other.chorusTimingProfile
            && enableChorusCorrelatedNoise == other.enableChorusCorrelatedNoise
            && chorusNoiseTransferFraction == other.chorusNoiseTransferFraction
            && chorusNoiseTransferCorrelation == other.chorusNoiseTransferCorrelation
            && useCircuitDerivedResonanceShape == other.useCircuitDerivedResonanceShape
            && enableResonanceSoftJunction == other.enableResonanceSoftJunction
            && useFixedVcfServiceFrequencyTrim == other.useFixedVcfServiceFrequencyTrim
            && useServiced439522VcfCalibration == other.useServiced439522VcfCalibration
            && useOriginalCardVcfCalibration == other.useOriginalCardVcfCalibration
            && resonanceCompensationShape == other.resonanceCompensationShape
            && enableCommonVcaNoise == other.enableCommonVcaNoise
            && enableCommonVcaControlNoise == other.enableCommonVcaControlNoise
            && enableCommonVcaOutputPole == other.enableCommonVcaOutputPole
            && enableOutputSummerMagnitudePole == other.enableOutputSummerMagnitudePole
            && enableOutputSummerAntialias == other.enableOutputSummerAntialias
            && enableChorusRateIsland == other.enableChorusRateIsland
            && enableContinuousChorusMuteLoading == other.enableContinuousChorusMuteLoading
            && enableChorusClockSourceSpread == other.enableChorusClockSourceSpread
            && enableChorusInverterSpread == other.enableChorusInverterSpread
            && enableChorusLargeSignalWetSwitch == other.enableChorusLargeSignalWetSwitch
            && enableOutputSummerLegSpread == other.enableOutputSummerLegSpread
            && enableChorusClockDependentHiss == other.enableChorusClockDependentHiss
            && useMeasuredChorusModeHissLevels == other.useMeasuredChorusModeHissLevels
            && enableChorusClockFeedthrough == other.enableChorusClockFeedthrough
            && useMeasuredChorusLineBalance == other.useMeasuredChorusLineBalance
            && enableHighPassBoostSpread == other.enableHighPassBoostSpread
            && enableVoiceFilterRateIsland == other.enableVoiceFilterRateIsland
            && enableVoiceIslandFrameShotCovariance
                == other.enableVoiceIslandFrameShotCovariance
            && enableVcfSettlingReconstruction == other.enableVcfSettlingReconstruction
            && enableOutputSummerMuteLoading == other.enableOutputSummerMuteLoading
            && enableCardJohnsonFloor == other.enableCardJohnsonFloor
            && enableOtaShotNoise == other.enableOtaShotNoise
            && enableBa662OutputMirrorNoise == other.enableBa662OutputMirrorNoise
            && enableBa662TailMirrorNoise == other.enableBa662TailMirrorNoise
            && aging == other.aging
            && outputRoute == other.outputRoute
            && headphoneLoadOhms == other.headphoneLoadOhms
            && enableHeadphoneAmplifierDynamics == other.enableHeadphoneAmplifierDynamics
            && enableHeadphoneIntrinsicNoise == other.enableHeadphoneIntrinsicNoise
            && outputSelector == other.outputSelector
            && outputLoadOhms == other.outputLoadOhms
            && outputCapacitancePf == other.outputCapacitancePf
            && outputMono == other.outputMono
            && vcfFastEarlyMode == other.vcfFastEarlyMode
            && enableSubDiodeControl == other.enableSubDiodeControl
            && enableSubStorageSkew == other.enableSubStorageSkew
            && useMeasuredSubStorageSkew == other.useMeasuredSubStorageSkew
            && enableResonanceHeadroomTemperature == other.enableResonanceHeadroomTemperature
            && enableResonanceServiceTrim == other.enableResonanceServiceTrim
            && enableConverterHoldDroop == other.enableConverterHoldDroop
            && enableRailRipple == other.enableRailRipple
            && aftertouchVcfDepth == other.aftertouchVcfDepth
            && aftertouchVcaDepth == other.aftertouchVcaDepth
            && aftertouchLfoDepth == other.aftertouchLfoDepth
            && velocityVcfDepth == other.velocityVcfDepth
            && velocityPwmDepth == other.velocityPwmDepth
            && unisonSync == other.unisonSync
            && unisonSpread == other.unisonSpread
            && chorusMono == other.chorusMono;
    }
    [[nodiscard]] constexpr bool operator!=(const EngineParameters& other) const noexcept
    { return !(*this == other); }
};

class YouKnowEngine
{
public:
    YouKnowEngine() noexcept;

    // The quality ladder. The requested factor is what the player asks for; the
    // applied factor is that request capped so the internal rate never has to
    // run further above the bandlimiting target than it needs to (see
    // updateProcessingRate), which is why a 192 kHz host already runs at 1x
    // with the highest setting selected, and in the product raised to the
    // internal-rate floor below, which is why a 22.05 kHz host runs at 2x
    // with 1x selected.
    static constexpr int minimumOversampleFactor = 1;
    static constexpr int maximumOversampleFactor = 4;
    // The host rates prepare() will run at. Anything outside this is clamped
    // into it rather than reaching the internal grid; see prepare().
    static constexpr double minimumSupportedSampleRate = 8000.0;
    static constexpr double maximumSupportedSampleRate = 768000.0;
    // The lowest internal grid the product runs the shared circuits on. A
    // host below it still oversamples, to the first rung that reaches
    // 44.1 kHz, so a 16, 22.05 or 32 kHz session plays the oscillators, VCF
    // and chorus on the grid an ordinary host gets and decimates to its own
    // rate. 4x is the deepest rung, so 8 kHz stops short at 32 kHz.
    // ProductFidelityProfile selects it (configureMinimumInternalRate); the
    // raw engine runs the requested factor, the coarse grids (8 kHz at 1x)
    // its endpoint fixtures qualify.
    static constexpr double minimumInternalRate = 44100.0;
    [[nodiscard]] static int minimumRunningFactorFor(double hostRate) noexcept
    {
        int factor = minimumOversampleFactor;
        while (factor < maximumOversampleFactor && hostRate * factor < minimumInternalRate)
            factor *= 2;
        return factor;
    }
    // Before prepare(): raise every applied factor to minimumRunningFactorFor
    // the host, and prepare the chorus support grids from that rung. Retained
    // across reset/prepare.
    [[nodiscard]] bool configureMinimumInternalRate(bool enabled) noexcept;
    [[nodiscard]] int minimumRunningFactor() const noexcept
    {
        return minimumInternalRate_ ? minimumRunningFactorFor(sampleRate_)
                                    : minimumOversampleFactor;
    }
    // The three rungs the panel offers, in increasing cost.
    static constexpr std::array<int, 3> oversampleFactors {
        minimumOversampleFactor, 2, maximumOversampleFactor };
    // Nearest supported rung at or below `factor`; hostile input falls to 1x,
    // which is the cheapest and can never overrun the internal grid.
    [[nodiscard]] static constexpr int sanitiseOversampleFactor(int factor) noexcept
    {
        if (factor >= 4)
            return 4;
        return factor >= 2 ? 2 : 1;
    }

    void prepare(double sampleRate, int maxBlockSize,
                 bool oversamplingEnabled = true);
    void prepare(double sampleRate, int maxBlockSize, int requestedFactor);
    // Reason restores its document-owned Quality value after constructing the
    // native object. Select that initial grid without paying the live-change
    // safety fade; this is called before the first note or processed sample.
    void setInitialOversamplingFactor(int factor) noexcept;
    // Returns true only when both the requested path and its safety fade are
    // ready. Reason may stop scheduling a silent device at that point.
    bool setOversamplingEnabled(bool enabled) noexcept;
    // Requests a rung of the quality ladder. Like the boolean form, the change
    // is deferred until the instrument is idle, and the return value says
    // whether it has been applied yet.
    bool setOversamplingFactor(int factor) noexcept;
    // Requests the rate islands' local rate (CircuitRate). It is part of
    // the same numerical grid as the quality rung: deferred until the
    // instrument is idle, applied under the same safety fade, and the return
    // value says whether it has been applied yet. Max is the default.
    bool setCircuitRate(CircuitRate rate) noexcept;
    // The fade-free initial selection, for the same pre-audio moment as
    // setInitialOversamplingFactor. Before prepare() it is simply retained.
    void setInitialCircuitRate(CircuitRate rate) noexcept;
    [[nodiscard]] CircuitRate getCircuitRate() const noexcept
    {
        return circuitRateApplied_;
    }
    // The local factor of the running voice circuit: 1, 2 or 4.
    [[nodiscard]] int getVoiceCircuitFactor() const noexcept
    {
        return voiceVcaAntialiasKernel_.factor;
    }
    // The voice circuit's local factor `rate` selects on an internal grid of
    // `processingRate`.
    [[nodiscard]] static int voiceCircuitFactorFor(
        double processingRate, CircuitRate rate) noexcept
    {
        return VoiceVcaAntialias::factorForRate(processingRate,
                                                rate == CircuitRate::Normal);
    }
    // Hosts that suspend silent callbacks must keep rendering through fade-in.
    [[nodiscard]] bool isOversamplingReady() const noexcept
    {
        return rateTransition_ == RateTransition::Idle
            && runsGrid(effectiveOversampleFactor(oversamplingRequested_),
                        circuitRateRequested_);
    }
    // Whether the running grid is the one this quality factor and circuit
    // rate select: the internal factor and both islands' local factors.
    [[nodiscard]] bool runsGrid(int factor, CircuitRate rate) const noexcept
    {
        const double processingRate = sampleRate_ * factor;
        return factor == oversampling_
            && voiceCircuitFactorFor(processingRate, rate)
                   == voiceVcaAntialiasKernel_.factor
            && ChorusRateIsland::factorForRate(processingRate, factor,
                   rate == CircuitRate::Normal, minimumRunningFactor())
                   == chorusRateIslandKernel_.factor;
    }
    void reset();
    // A host's transport stop is not a power cycle. `reset()` above is the
    // cold one -- `prepare()` and a device change use it -- and returns every
    // state to the moment the instrument was switched on. This one clears the
    // same sounding voices, tails and transient controllers but leaves the
    // modelled circuit state that outlives a run where it was, as the voice
    // cards' own component trims already do: a chassis that has been powered
    // for ten minutes is still warm when the transport stops.
    void resetForHostStop();
    using ParameterInputSource = OriginalPerformance::ParameterInputSource;
    void setParameters(const EngineParameters& parameters,
        ParameterInputSource source = ParameterInputSource::Panel);
    // Session-only optional original A-5 -> module UART -> B-2 execution.
    // Switching clears notes and output tails, retaining live controllers.
    // This installs a coherent time-zero warm panel, not a cold boot.
    void setOriginalPerformanceMode(bool enabled) noexcept;
    [[nodiscard]] bool originalPerformanceMode() const noexcept { return originalPerformanceEnabled_; }
    [[nodiscard]] bool originalPerformanceHealthy() const noexcept { return originalPerformanceHealthy_; }
    [[nodiscard]] const OriginalPerformance& originalPerformance() const noexcept { return originalPerformance_; }
    // Complete incoming DIN packet, serialized once in the caller's order.
    // Unlike parameter adoption, equal-value packets still occupy wire time.
    // The caller may reflect decoded controls with MidiReflection afterward;
    // that changes neither physical panel positions nor received traffic.
    [[nodiscard]] bool receiveOriginalPerformanceMidi(
        Span<const std::uint8_t> bytes) noexcept;
    // Published native controls use explicit field ownership, even when their
    // value equals the MIDI-owned tone. Same 25-bit order as panelParameters.
    // Disabled/unprepared engines ignore this physical-panel-only operation.
    void applyOriginalPerformancePanelEdit(const EngineParameters& parameters,
        std::uint32_t fields) noexcept;
    // Rack product extension: VOICES=1 follows the newest distinct held key,
    // returning to the previous held key on release, in every key mode.
    // Before prepare only; retained across reset/prepare/quality changes.
    // The reference engine keeps the original no-steal/high-note policies.
    [[nodiscard]] bool configureSingleVoiceLastNotePriority(bool enabled) noexcept;
    // Direct Poly hosts may retain each physical card's power-on glide word,
    // even before it has played. Unison already does so in the core by default.
    // Before prepare only; retained across reset/prepare. Mono and extra cards
    // keep first-note startup; explicit widening of an established Unison stack
    // keeps its inherited-origin policy.
    [[nodiscard]] bool configurePhysicalVoicePowerOnGlide(bool enabled) noexcept;
    // Rack source/resonance balance: scale the voiced source-to-filter transfer
    // and compensate at the final digital boundary, preserving internal VCF
    // self-oscillation trim. Reference default 1; finite 0.25..2, before prepare
    // only. Retained across reset/prepare/quality changes. This is a product
    // calibration, not a measured original-card resistor or a stored control.
    [[nodiscard]] bool configureFilterSourceBalance(float scale) noexcept;
    // Post-circuit product calibration, without changing any internal drive.
    // Before prepare only; finite 0.125..16. Reference default 1. Retained
    // across reset/prepare/quality changes. Output may exceed digital full scale.
    [[nodiscard]] bool configureOutputGain(float gain) noexcept;
    // Comparison-only circuit calibration. Call before prepare(); an invalid
    // calibration or a prepared engine is rejected without changing state.
    // No public plug-in parameter, preset byte or shipping default selects it.
    [[nodiscard]] bool configureCoupledMixer(
        const CoupledSubMixer::Calibration& calibration) noexcept;
    // Before prepare(): effective TOTAL resistance seen by
    // C56/C50 in the independent one-pole model, including source impedance.
    // The 1k..1M numerical domain is not an installed-unit tolerance. Retained
    // across reset/prepare/quality changes; the raw reference stays 33k and
    // ProductFidelityProfile selects the documented hybrid input estimate.
    // Mutually exclusive with configureCoupledMixer, which solves C56 itself.
    [[nodiscard]] bool configureModuleInputCouplingResistanceOhms(
        double totalResistanceOhms) noexcept;
    [[nodiscard]] double moduleInputCouplingResistanceOhms() const noexcept;
    // Before prepare(): derive C59's nominal load from the fixed per-card
    // service input trim, the hybrid's 4.7k/560-ohm input, and VR30/R112.
    // Retained across reset/prepare. ProductFidelityProfile selects this;
    // raw reference fixtures retain the historical R108-only 82k bound.
    // This changes the unity-passband coupling pole, never the signal gain.
    [[nodiscard]] bool configureServiceDerivedVcaCoupling(bool enabled) noexcept;
    // Before prepare(): select the fixed chorus support circuit. The named
    // nominal transistor model and its source assumptions live in Chorus.cpp.
    // Reset and host-quality changes retain the selection; no preset changes it.
    [[nodiscard]] bool configureChorusSupport(ChorusSupportProfile profile) noexcept;
    [[nodiscard]] bool configureChorusBbdTransferProfile(ChorusBbdTransferProfile profile) noexcept;
    [[nodiscard]] bool configureChorusBbdInsertionGainProfile(ChorusBbdInsertionGainProfile profile) noexcept;
    // Before prepare(): one scale on the saw, pulse and sub legs of every
    // WAVE node, the source-to-filter level OQ-15 leaves voiced; noise has
    // its own TP8 trim and is untouched. process() divides it back out at
    // the final digital boundary, as it does the VCA service gain, so the
    // oscillators keep their loudness and only their drive changes. Retained
    // across reset/prepare; the raw reference stays 1. The 0.25..2 domain is
    // numerical, not a tolerance. Mutually exclusive with
    // configureCoupledMixer, whose calibration sets its own source scale.
    [[nodiscard]] bool configureOscillatorLevelScale(float scale) noexcept;
    [[nodiscard]] float oscillatorLevelScale() const noexcept
    {
        return oscillatorLevelScale_;
    }
    // Before prepare(): relative pulse-leg level at the WAVE node, including
    // its pinned DC and the C56 priming/idle paths. Unlike the common oscillator
    // drive scale this is not divided out at the output: it changes pulse/saw
    // balance. Raw reference 1; 0.25..2 is a numerical domain, not a tolerance.
    // Retained across reset/prepare. A coupled-mixer calibration owns its own
    // source coordinates and cannot be combined with this scale.
    [[nodiscard]] bool configurePulseLevelScale(float scale) noexcept;
    [[nodiscard]] float pulseLevelScale() const noexcept { return pulseLevelScale_; }
    // Comparison only, before prepare(): six IC26 ENV/GATE holds with an
    // explicitly supplied effective resistance and ideal bus. No calibrated
    // installed profile or shipping/preset parameter is implied. All six
    // configurations must validate; rejection leaves the previous set intact.
    [[nodiscard]] bool configureEnvelopeHolds(
        const std::array<EnvelopeHoldCircuit::Configuration, 6>& configuration) noexcept;
    // Comparison/calibration reference frequency for one instrument. Call
    // before prepare(); retained across reset/prepare, never a preset or host
    // parameter. The 7.2..8.8 MHz engineering domain keeps the event walk
    // bounded; it is NOT a measured resonator tolerance. This setter alone
    // generates no drift; the separately enabled temperature proxy can move
    // the effective clock around this reference.
    [[nodiscard]] bool configureDcoMasterClockHz(double frequencyHz) noexcept;
    // Explicit reduced reset circuit; before prepare only, retained across
    // reset/prepare. No preset or shipping default supplies unknown MC5534A
    // gate width, discharge resistance or clamp voltage. See parameter units
    // and the numerical comparison domain in DcoResetCircuit::Calibration.
    [[nodiscard]] bool configureDcoResetCircuit(
        const DcoResetCircuit::Calibration& calibration) noexcept;
    [[nodiscard]] bool usesDcoResetCircuit() const noexcept
    {
        return dcoResetCircuitEnabled_;
    }
    [[nodiscard]] double dcoMasterClockHz() const noexcept
    {
        return masterClockHz * dcoMasterClockRatio_;
    }
    // Explicit component-substitute temperature shape. With it enabled, the
    // configured master Hz is the frequency AT referenceCelsius (-20..80 C).
    // Before prepare only; no curve or spread is claimed for the OEM KMFC.
    [[nodiscard]] bool configureDcoTemperatureProxy(
        bool enabled, double referenceCelsius) noexcept;
    // Before prepare only. Settled starts the EXISTING shared thermal model
    // at its asymptote, including the VCA, OTA headroom and temperature display.
    [[nodiscard]] bool configureThermalStart(bool settled) noexcept;
    // User-selected software startup time, not the original chassis's measured
    // heating rate. 63.2% at 3 s; 95% at 9 s. Retains the existing 15 C rise.
    static constexpr double thermalWarmupTimeConstantSeconds = 3.0;
    // Tr19's storage time, the delay between its base drive falling and its
    // collector rising (see EngineParameters::enableSubStorageSkew). Toshiba's
    // 2SC1815 sheet lists no switching times; comparable-era small-signal
    // NPN switches specify the class -- 2N3904 t_s 200 ns max, 2N2222A
    // 225 ns typical, both at Ic 10 mA with 1 mA of base drive -- and that
    // class value is carried here at an unmatched installed drive, a
    // borrowed estimate rather than a measured Tr19 figure. Not scaled by
    // Unit Character: it is a nominal property of the part, not a tolerance.
    // https://www.onsemi.com/pdf/datasheet/2n3903-d.pdf
    // https://www.onsemi.com/pdf/datasheet/p2n2222a-d.pdf
    static constexpr double subSwitchStorageSeconds = 0.2e-6;
    // Tr19's storage time as measured on Juno-106 #439522, whose DCOs and
    // sub switch are original (its VCF/VCA cards are not). Sub-only C4 at
    // 16' (65.04 Hz) in three hash-identified takes:
    // - osc_calibrate_new_bip.aif, 192 kHz, 5.0-6.3 s (MIDI sha256
    //   48311413...): the even/odd harmonic ratio of 290 harmonics, 1-35 kHz,
    //   follows a pure 5.82 us delay to 0.036 dB RMS. Interpolated edges in
    //   the time domain give 5.77 us. The same analysis of this engine's
    //   render recovers its 0.2 us.
    // - osc_test_bip.aif (sha256 b0309cd3...) and 106_calibration_bip.aif
    //   (a9282c4a...), both 96 kHz: flat even series at -58.9 and -58.7 dBc,
    //   i.e. 5.55 and 5.68 us. In the first take the series stays flat from
    //   SUB byte 51 to 127, so the skew does not depend on level.
    // The two recordings share this engine's polarity, and in both the
    // shortened half is the D6-conducting one, the sign modelled above.
    // Saw and pulse share the same downstream chain without such a skew, so
    // it is not the replacement cards. A base driven straight from pin 13,
    // with no speed-up network, explains a storage time this far past the
    // 2N3904 test-condition class. It is one unit's Tr19, not a population
    // figure, and the f_sub scaling follows from the mechanism: every take
    // is at one pitch.
    // https://lewisfrancis.com/nwio/osc_calibrate_new_bip.aif
    // https://lewisfrancis.com/nwio/osc_test_bip.aif
    // https://lewisfrancis.com/nwio/106_calibration_bip.aif
    static constexpr double subSwitchStorageMeasuredSeconds = 5.82e-6;
    void noteOn(int midiNote, float velocity);
    void noteOff(int midiNote);
    // Original uses native local keyboard contacts independently of DIN.
    // Direct and pitches outside the physical keyboard retain the existing
    // MIDI adapter. The UI aggregates channel owners before calling these.
    void noteOnFromLocalKeyboard(int midiNote, float velocity);
    void noteOffFromLocalKeyboard(int midiNote);
    void clearLocalKeyboardNotes() noexcept;
    // Audio-thread query for host event ordering. Counts include overlapping
    // presses and keys dropped by the full assigner, independently of voices.
    [[nodiscard]] bool isNoteHeld(int midiNote) const noexcept
    {
        return midiNote >= 0 && midiNote < 128
            && heldNoteCounts_[static_cast<std::size_t>(midiNote)] != 0;
    }
    // Reason's monophonic Note/Gate CV changes pitch while Gate remains high.
    // Move one unambiguous held assignment without restarting its envelope.
    bool retargetHeldNoteLegato(int oldMidiNote, int newMidiNote) noexcept;
    // Re-pressing the selected hardware POLY button leaves the visible mode
    // unchanged but still gates, clears and rescans all held assignments.
    void reassertKeyMode() noexcept;
    // Releases every sounding key through the normal envelope path, as a
    // controller asking for all notes off means. `allNotesOff` is the hard
    // stop, for all-sound-off and for panic.
    void releaseAllNotes();
    void allNotesOff();
    // MIDI CC120 stops voices/tails without resetting performance controls.
    // Panic and host transport reset keep their separate reset semantics.
    void allSoundOff();
    // The bender lever: left/right bends pitch, and sweeps the filter when the
    // VCF bender slider is up. Its separate LFO axis arrives as the mod wheel.
    void setPitchBend(float normalisedBipolar) noexcept;
    void setModWheel(float amount) noexcept;
    void setSustainPedal(bool down) noexcept;
    void setChannelAftertouch(float pressure) noexcept;
    [[nodiscard]] float channelAftertouch() const noexcept { return channelAftertouch_; }
    void process(float* left, float* right, int numSamples);
    // For hosts that stop calling process() once the voices fall silent. With
    // no voice sounding and no assignment pending, the summed voice bus is
    // exactly zero: only active cards are summed, and a retired card's
    // amplifier is shut. What the jacks carry then comes from the shared path
    // alone -- the common VCA, the chorus with its BBD hiss while it is
    // engaged, the output summer and network -- and this renders it exactly
    // as process() would. The physical cards hold their complete state
    // instead of free-running, as they would across the host's skipped
    // callbacks, so the next note starts where a skipped interval leaves it.
    // Otherwise this is process().
    void processHoldingIdleCards(float* left, float* right, int numSamples);
    // Call only for a silent interval the host wrapper does not process().
    // Preserve tempo timing without rendering the dormant audio circuitry.
    void advanceSilentLfoSync(int numSamples) noexcept;

    [[nodiscard]] int getActiveVoiceCount() const noexcept { return activeVoiceCount_; }
    // Original retains the hardware's six-card allocator. Its Unison product
    // extension admits only the requested first 1..6 cards to the audio bus;
    // Poly1/Poly2 keep all six because the firmware rotates their assignments.
    [[nodiscard]] int getEffectiveVoiceLimit() const noexcept;
    // A Key Mode change completes on the converter scan. Rack hosts may stop
    // scheduling silent devices, so the adapter must keep that scan moving
    // even before its held notes have been assigned to active voices.
    [[nodiscard]] bool hasPendingVoiceAssignment() const noexcept
    {
        return assignmentRescanPending_;
    }
    // The rate the engine actually runs its output grid at, which is the host's
    // once it has passed the guards in prepare(). A host that reports nothing
    // usable is not the rate the panel should be displaying.
    [[nodiscard]] double getSampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] int getOversamplingFactor() const noexcept { return oversampling_; }
    [[nodiscard]] int getRequestedOversamplingFactor() const noexcept
    {
        return oversamplingRequested_;
    }
    [[nodiscard]] bool isOversamplingEnabled() const noexcept
    {
        return oversamplingRequested_ > 1;
    }
    [[nodiscard]] int getProcessingLatencySamples() const noexcept;
    // Panel display support. Plain relaxed reads of engine state; the plug-in
    // copies them into atomics for the editor.
    [[nodiscard]] float getDisplayEnvelope() const noexcept { return displayEnvelope_; }
    [[nodiscard]] float getDisplayLfo() const noexcept { return displayLfo_; }
    [[nodiscard]] int getDisplayVoiceMask() const noexcept { return displayVoiceMask_; }
    [[nodiscard]] float getDisplayTemperatureC() const noexcept
    {
        // Like the droop below: Unit Character scales the warmup the cards
        // actually see, so the thermometer reports the same rise the audio
        // model applies -- ambient, at Character zero.
        return 25.0f
             + 15.0f * activeParameters_.calibration
                     * thermalWarmupFraction_;
    }
    [[nodiscard]] float getDisplayRailDroopVolts() const noexcept
    {
        // The stored droop is a pure load measure; Unit Character scales the
        // sag the cards actually see. Report what they see.
        return powerSupplyDroop_ * activeParameters_.calibration;
    }

    // ------------------------------------------------------------------
    // Modelled hardware laws.
    //
    // These are the circuit's own transfer relations, exposed as pure
    // functions so the regression suites can check them against the
    // service-note anchors and against an independent numeric solve without
    // reaching into a live voice. The README's "How it works" records
    // where every constant below comes from, and its "Known gaps" the
    // evidence that would close each one still voiced.
    // ------------------------------------------------------------------

    // Nominal clock the range divider feeds the note timer: the 8 MHz master
    // divided by 8, 4 or 2 for 16', 8' and 4'.
    [[nodiscard]] static double rangeClockHz(DcoRange range) noexcept;
    // One B-2 pitch conversion produces both values which the voice CPU later
    // writes as a single logical transaction: the M82C53 count and the
    // unshifted 12-bit ramp-current DAC code. `pitchWord` is the firmware's
    // unsigned 8.8 semitone coordinate, including its 0x1818 master offset.
    struct DcoPitchPair
    {
        std::uint32_t divider;
        std::uint16_t cvCode;
    };
    [[nodiscard]] static DcoPitchPair dcoPitchPair(
        std::uint16_t pitchWord) noexcept;
    // Host MASTER TUNE is continuous +/-50 cents; B-2 consumes one signed
    // byte in units of 1/256 semitone, so the positive hardware endpoint is
    // +127 units (+49.609375 cents) while the negative endpoint reaches -128.
    [[nodiscard]] static std::int16_t masterTunePitchWordOffset(
        double cents, bool allowHostExtension = false) noexcept;
    // Pitch Wheel remains a normalised host control, but B-2 receives the
    // assigner's reduced signed byte and combines it with the eight-bit DCO
    // sensitivity using truncating integer shifts. The maximum is therefore
    // 3063 pitch units (11.96484375 semitones), not an ideal twelve.
    [[nodiscard]] static std::int32_t dcoPitchBendWordOffset(
        float normalisedBipolar, float depth) noexcept;
    // The bender's filter axis from the same assigner command: the one-sided
    // bend byte (zero at rest, otherwise twice the magnitude plus one) times
    // the VCF sensitivity ADC byte, shifted right four times, signed by the
    // command. 4064 counts at full deflection and full sensitivity.
    [[nodiscard]] static std::int32_t vcfBendCountsWord(
        std::int16_t command, std::uint8_t sensitivity) noexcept;
    // The stored DCO-LFO slider selects a byte from B-2's nonlinear depth
    // table. A compact generator preserves that table's exact observable law
    // without distributing a ROM dump.
    [[nodiscard]] static std::uint8_t dcoLfoDepthScale(
        std::uint8_t storedDepth) noexcept;
    // B-2 multiplies the panel scaler by the shared delay byte, adds the CC1
    // path, saturates that combined depth, then multiplies the 14-bit triangle
    // accumulator into the same signed 8.8 master-pitch word.
    [[nodiscard]] static std::int32_t dcoLfoPitchWordOffset(
        std::uint16_t accumulator, bool positivePolarity,
        std::uint8_t delayByte, std::uint8_t storedDepth,
        std::uint8_t modWheel, std::uint8_t benderSensitivity) noexcept;
    // The VCF axis of the same onset-scaled LFO: B-2 keeps the high byte of
    // the doubled panel byte times the delay byte, then multiplies the 13-bit
    // accumulator into it and halves, so the cutoff term is
    // (accumulator * depth) >> 9 counts, signed by the polarity bit.
    [[nodiscard]] static std::int32_t vcfLfoCountsWord(
        std::uint16_t accumulator, bool positivePolarity,
        std::uint8_t delayByte, std::uint8_t storedDepth) noexcept;
    // Envelope RAM retains 14 bits until the doubled ENV byte is multiplied
    // into it. The separate voice-VCA DAC has already discarded two bits and
    // is not a valid source for this product.
    [[nodiscard]] static std::uint16_t vcfEnvelopeCountsWord(
        std::uint16_t envelopeLevel, std::uint8_t storedDepth) noexcept;
    // Key follow consumes the voice's 8.8 portamento word, before master tune,
    // bend and DCO-LFO. Signed input also preserves the host transpose extension
    // below note zero; actual voice-CPU words are unsigned.
    [[nodiscard]] static std::int32_t vcfKeyFollowCountsWord(
        std::int32_t voicePitchWord, std::uint8_t storedDepth) noexcept;

    // Convenience adapter for a requested middle-range frequency. Production
    // constructs the 8.8 coordinate directly; this keeps the circuit-law seam
    // useful without making a hertz value part of the firmware model.
    [[nodiscard]] static std::uint32_t dcoDivider(double frequencyHz) noexcept;
    // The frequency that count actually produces at the selected range. Pitch
    // is quantised to this grid, which is why slow bends and vibrato staircase
    // on high notes.
    [[nodiscard]] static double dcoQuantisedFrequency(std::uint32_t divider,
                                                      DcoRange range) noexcept;

    // Cutoff control chain. Modulation is summed in the converter's own count
    // domain ahead of the antilog stage, exactly as the hardware sums it, so
    // every modulation source is exponential in hertz. The firmware clamps the
    // summed accumulator to 14 bits and hands the top 12 to the converter, so
    // the digital part of the control voltage moves in 4-count steps and can
    // never ask for less than the law's own base frequency.
    static constexpr float vcfBaseFrequencyHz = 5.53f;
    static constexpr float vcfCountsPerOctave = 1143.0f;
    static constexpr float vcfCountsCeiling = 16383.0f;
    static constexpr float vcfDacCountStep = 4.0f;
    [[nodiscard]] static float vcfCutoffHz(float counts) noexcept;
    [[nodiscard]] static float vcfPanelCounts(float panelPosition) noexcept;

    // The firmware-verified resonance path ends at the shared 12-bit DAC
    // code. Everything from that code to loop gain, input compensation and
    // oscillation-frequency correction is kept together here as one named,
    // replaceable sound-design profile. Most of its constants remain voiced:
    // they preserve YouKnow's established sound rather than asserting a
    // measured code-to-loop transfer.
    //
    // The *endpoint* is no longer voiced. Roland's ADJUSTMENT section trims
    // every card, at BANK 3 with C4 held, to a 4.8 Vp-p self-oscillating sine
    // at 248 Hz -- two steps taken on one card in one state. The suite used to
    // check the frequency and never the amplitude, and the model sat 4.1 dB
    // under it at 2.99 Vp-p.
    //
    // The two anchors are coupled, so neither can be satisfied alone: the
    // limit cycle grows with loop gain, and the stage tanh's compression at
    // that larger amplitude pulls the oscillation flat. That coupling used to
    // be absorbed by a fitted quadratic in loop gain, which lifted cutoff at
    // every resonance setting -- +32 cents at panel 0.50 and +116 at 0.80 --
    // where the cascade carries no limit cycle and there is nothing to
    // correct. The correction is now the reciprocal of the cascade's own
    // describing-function gain at the limit cycle its loop gain sustains
    // (`frequencyTrim` below), so it is identically 1 wherever there is no
    // oscillation and only `maximumFeedback` remains to be solved. What stays
    // voiced is the quadratic-then-linear panel curve between the ends.
    //
    // Both cutoff anchors read 248 Hz at converter code 6272 -- the service
    // ADJUSTMENT's self-oscillation trim and, at resonance 0, the measured
    // code-to-frequency table OQ-18 carries -- so the model owes an
    // oscillation that lands on its own small-signal law, which is exactly
    // what cancelling the droop delivers.
    struct VoicedResonanceCompatibilityProfile
    {
        // Reported at 67.7 by an independent reverse-engineering of the same
        // module, which is why this one is not a free parameter of the solve.
        // The dksynth-lineage reconstruction netlist (Open80017a) carries
        // exactly this network -- VCF OUT through 100k against a 1.5k shunt
        // into the resonance OTA -- whose loaded read is (100k+1.5k)/1.5k,
        // the reported 67.7; this ratio keeps the unloaded 100/1.5 form as
        // the established coordinate of the solve.
        static constexpr float loopDividerRatio = 100000.0f / 1500.0f;
        static constexpr float loopHeadroomVolts =
            2.0f * 0.026f * loopDividerRatio;
        // Four identical one-poles carry 45 degrees each at their own corner,
        // where each contributes 1/sqrt(2), so the loop closes at a gain of 4
        // and at the corner itself. That is the cascade's oscillation
        // threshold, and it is where `frequencyTrim` stops being 1.
        static constexpr float nominalOscillationFeedback = 4.0f;
        static constexpr float nominalOscillationTravel = 0.9f;
        // Solved against the 4.8 Vp-p service trim; was a voiced 4.19, then a
        // jointly solved 4.51. It is now the only free constant in the
        // endpoint solve, because the frequency correction below is derived:
        // the amplitude anchor alone fixes it and the 248 Hz anchor is a
        // prediction rather than a second fit. Re-solved against the
        // amplitude alone once the joint trade was gone, which is what moved
        // the rendered limit cycle from 4.83 Vp-p on to 4.80.
        static constexpr float maximumFeedback = 4.504f;
        // How much of the resonance OTA's own input signal reaches the first
        // stage alongside the feedback -- the term that decides how much
        // bottom the instrument keeps as resonance opens.
        //
        // Two independent readings of the same network now exist, and they
        // agree on the mechanism and on the linear-in-k form but not on the
        // number. At DC each stage's input node is held at zero by its own
        // integrator, so with the OTA's gm written as k the transfer is
        //   V_out = (R_fb/R_in) V_in (1 + c k) / (1 + k),
        //   c = (R_in/R_fb) * (R_out_leg) / (R_in_leg),
        // and gm cancels: the slope is resistor-only.
        //
        //   Roland, JUNO-6 (MAY.10,1982) and JUNO-60 (April 10, 1983) CPU
        //   BOARD p. 9, drawing the discrete IR3109 + BA662 circuit the
        //   A1QH80017A integrates: R14 10k in, R7 68k stage-1 feedback,
        //   R5 47k + R2 1.5k from VCF IN, R3 100k + R1 1.5k from VCF OUT.
        //     c = (10/68) * (101.5/48.5) = 0.307762
        //   Open80017a (Thomas Herpoel, Rev 0.2, 2024-02-28), the published
        //   reconstruction on LM13700s: R3 4.7k in, R5 68k feedback,
        //   R1 24k + R2 1.5k from VCF IN, R25 100k + R26 1.5k from VCF OUT.
        //     c = (4.7/68) * (101.5/25.5) = 0.275116
        //
        // They disagree 2.1x on the stage-1 input resistor and 2x on the +
        // leg, and land 12 % apart only because those errors compensate. That
        // is NOT the situation that licensed the 47 kOhm VCA load above,
        // where drawing and reconstruction agreed; here two sources bound the
        // magnitude without fixing it, which is this project's
        // voiced-in-bracket class. Shipped at the bracket's floor on the
        // NOISE-onset precedent -- the end that claims least -- with the
        // Roland-drawn value kept beside it for the A/B the bracket invites.
        // The 80017A's own thick-film resistors are unmarked and unmeasured;
        // OQ-09's measured family still owns the point value.
        // A third reading now exists, and it is the first measured on an
        // ORIGINAL rather than read off a drawing or a clone: a technician's
        // ohmmeter survey of a de-potted 80017A
        // (https://sounddoctorin.com/synthtec/roland/juno106.htm) reads the
        // resonance OTA's non-inverting leg as 5.1k against 1.5k and the
        // stage-1 series input as 3.9k, giving c = (3.9/68)(101.5/6.6) =
        // 0.882 -- three times the floor below, 6.9 dB more passband
        // compensation at full resonance. The same survey independently
        // confirms three things this model already ships: 68k between the
        // IR3109 stages, 560 ohm shunts, and 47k on the VCA BA662's output
        // (see VoiceVcaSignalLaw::loadOhms), plus ~250 pF stage capacitors,
        // which settles poleCapacitorFarads on 240 pF and makes 270 pF the
        // clone's value rather than Roland's.
        //
        // Taken at face value that would be three times the floor below. It
        // is not, and the arithmetic that shows why also settles which reading
        // describes this module. Those are IN-CIRCUIT readings, and in-circuit
        // ohmmetry reads low through parallel paths. Against the Open80017a
        // topology the predicted readings are what he actually saw:
        //   R1  24k  in parallel with (4.7 + 1.5 + 0.56)k = 5.27k, read 5.1k
        //   R3  4.7k in parallel with (24 + 1.5)k          = 3.97k, read 3.9k
        // and every value the two sources agree on -- 68k, 100k, 47k, 1.5k,
        // 560 and the 4.7k VCA input -- is one whose parallel path is
        // negligible, while both disagreements are in the direction a parallel
        // path forces. A second independent original is therefore consistent
        // with 4.7k and 24k, which is the reading shipped below, and the
        // sibling drawing's 10k/47k is the discrete JUNO-6/60's own
        // proportioning rather than the potted hybrid's.
        //
        // So the bracket did not widen. The floor is the best-supported
        // reading of the 106's own module, and it is what ships.
        static constexpr float drawnInputCompensationPerFeedback =
            (10000.0f / 68000.0f)
            * ((100000.0f + 1500.0f) / (47000.0f + 1500.0f));
        static constexpr float inputCompensationPerFeedback =
            (4700.0f / 68000.0f)
            * ((100000.0f + 1500.0f) / (24000.0f + 1500.0f));
        // The former value, retained bit-exactly for controlled A/B renders.
        // It was voiced with no derivation behind it and sits 17 % below the
        // bracket's floor, so it is no longer a defensible default.
        static constexpr float legacyInputCompensationPerFeedback = 0.2296f;

        [[nodiscard]] static float loopGain(float panelPosition) noexcept;
        // `shape` selects which reading of the bracket is applied; the
        // default is the shipped floor. Defaulted so the research fixtures in
        // Tools/ keep their one-argument call.
        [[nodiscard]] static float inputCompensation(
            float feedback,
            ResonanceCompensationShape shape
                = ResonanceCompensationShape::Reconstruction) noexcept;
        // The bare coefficient c, without the 1 + c*k the split form wants.
        // The differential form needs it because c multiplies the drive
        // inside the resonance pair's own tanh.
        [[nodiscard]] static constexpr float compensationCoefficient(
            ResonanceCompensationShape shape) noexcept
        {
            return shape == ResonanceCompensationShape::Drawn
                ? drawnInputCompensationPerFeedback
                : (shape == ResonanceCompensationShape::Legacy
                       ? legacyInputCompensationPerFeedback
                       : inputCompensationPerFeedback);
        }
        // The reciprocal of the pole scaling the cascade's own limit cycle
        // imposes on itself, as a function of the loop gain that sustains it.
        // Exactly 1 at and below `nominalOscillationFeedback`, where there is
        // no limit cycle. See the derivation over `frequencyTrim`'s body.
        [[nodiscard]] static float frequencyTrim(float feedback) noexcept;
    };

    // OQ-09 shipping shape, selectable through
    // `useCircuitDerivedResonanceShape`. The
    // 2026-08-20 junction-level read of the module board's control chain --
    // shared 0..+10 V RESO CV hold standing on the +0.26 V VR34 standoff
    // (`standoffVolts` below), per-card series trimmer plus 27 kOhm into a
    // grounded-base 2SA1015-class stage, collector straight into the
    // resonance BA662's control pin with no converter drawn anywhere on the
    // path -- makes the control current linear in the held voltage above one
    // emitter-junction drop. With the BA662 architecture's gm linear in its
    // control current (Rohm BA6110 and Alfa AS662 bracket data), loop gain is
    // linear in the stored byte above that onset. The per-card trimmer sets
    // only the slope, which is exactly what the 4.8 Vp-p service adjustment
    // calibrates away, so the anchored endpoint is the voiced profile's own
    // `maximumFeedback` and the onset above the standoff is the one new
    // constant. Between those ends nothing here is measured: this is a
    // derivable shape beside the retained voiced compatibility curve, and
    // OQ-09's measured response-versus-resonance family can still supersede
    // it.
    struct CircuitDerivedResonanceProfile
    {
        // Byte 127 -> aligned word 0x3F80 -> physical code 4064 on IC27b's
        // positive branch: 10.026514 V after its drawn bias-network loading.
        static constexpr float controlFullScaleVolts = static_cast<float>(
            ControlDac::positiveSpanVolts(ControlDac::storedMaximumCode));
        // Nominal silicon emitter-junction drop of the grounded-base stage.
        // One reconstruction lineage reads ~150 mV for a *calibrated* card
        // (atosynth); that trimmed figure is recorded under OQ-09 and not
        // adopted -- the nominal drop is the defensible uncalibrated prior.
        static constexpr float onsetVolts = 0.6f;
        // The hold does not start at 0 V. Service Notes p. 18 section 3
        // trims VR34 for +0.25...+0.27 V at TP7 with the D/A forced to 0 V,
        // and p. 13 injects VR34 through R127 470k into IC27b's summing
        // input, so that standoff is an additive constant on the whole
        // 0..+10 V branch TP7 feeds; p. 8's timing chart routes TP7 through
        // IC26 to RES. CV alongside VCA CV and NOISE LEVEL. The p. 13
        // resonance leg -- IC26 ch6 into C86, IC22c follower, the RESO. CV
        // bus, per-card VR26 20KB and R107 27k into Tr18's emitter with its
        // base grounded -- has no bias or pull-down resistor (the noise leg's
        // R114 2.2M has no counterpart here), so the standoff reaches the
        // junction undivided and the drop above is measured from it, not
        // from 0 V. Trimmed midpoint, anchored; the same rail state
        // VoiceVcaControlLaw's `turnOn` is expressed on top of.
        static constexpr float standoffVolts = 0.26f;
        static constexpr float onsetTravel =
            (onsetVolts - standoffVolts) / controlFullScaleVolts;

        [[nodiscard]] static float loopGain(float panelPosition) noexcept;
        // Tr18, p.13: R107=27k plus VR26=0..20k feeds its emitter; base
        // is grounded and collector drives the resonance BA662. Reuse the
        // same named 25 C 2SA1015 prior as Tr22/chorus (beta200, Vbe=.61
        // at Ic=.65096556mA), not a new fitted turn-on voltage. The existing
        // return law k*H*tanh(u) corresponds to current into the 68k summer,
        // so the service endpoint implies Ic=k_max*H/68k. That current and
        // the exponential junction solve R107+VR26 (about42k, VR26~15k),
        // inside Roland's drawn trim range. This is a nominal conditional
        // calibration, not a measurement of an original trimmer or Is.
        // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=13
        // https://media.digikey.com/PDF/Data%20Sheets/Toshiba%20PDFs/2SA1015.pdf#page=2
        // Is(T), installed beta and the trimmed current remain unknown;
        // Vt and Is stay together at the declared reference temperature.
        static constexpr double junctionThermalVolts =
            1.380649e-23 * 298.15 / 1.602176634e-19;
        static constexpr double junctionBeta = 200.0;
        static constexpr double junctionReferenceVbe = 0.61;
        static constexpr double junctionReferenceCollectorAmps =
            0.0006509655627366167;
        static constexpr double r107Ohms = 27000.0;
        static constexpr double vr26MaximumOhms = 20000.0;
        static constexpr double serviceCollectorAmps =
            VoicedResonanceCompatibilityProfile::maximumFeedback
            * VoicedResonanceCompatibilityProfile::loopHeadroomVolts / 68000.0;
        static constexpr int junctionTableSteps = 4096;
        [[nodiscard]] static double junctionSeriesOhms() noexcept;
        [[nodiscard]] static double junctionCollectorCurrent(double holdVolts) noexcept;
        [[nodiscard]] static const std::array<float, junctionTableSteps + 1>&
            junctionLoopGainTable();
        [[nodiscard]] static float junctionLoopGain(float panelPosition) noexcept;
        // Compensation and frequency correction operate in the loop-gain
        // coordinate and belong to the mechanism, not the shape, so this
        // profile shares the voiced profile's functions for both.
    };

    // NOISE LEVEL shape, selectable through `useCircuitDerivedNoiseLevelShape`.
    // Module board p. 13 draws the scanned NOISE LEVEL hold (IC21/22 pin 14)
    // into VR32 100KB and R115 10 kOhm in series, then into a node that R114
    // 2.2 MOhm pulls towards -15 V and that is Tr22's emitter; Tr22's base is
    // grounded and its collector goes straight into IC14 (BA662) pin 1, the
    // level OTA's control input. The control current is therefore the hold
    // voltage less one emitter-junction drop, divided by the series
    // resistance, less R114's pull-down -- zero until the hold clears that
    // sum and linear above it. With the BA662 architecture's gm linear in
    // control current (the same premise as CircuitDerivedResonanceProfile),
    // the noise level is linear in the stored byte above the onset. The
    // shape is derived from the drawn topology; the hold's standoff is
    // anchored (p. 18 section 3); the onset magnitude is voiced-in-bracket
    // because VR32's installed position is untraced. Full level is
    // unchanged: drive(1) = 1, so noiseMixVolts and the 4 Vp-p TP8 anchor
    // (p. 19 section 9, read at TP8 = CH1 VCA OUT with NOISE 10 / LEVEL 5)
    // keep their calibration.
    //
    // The BA662's input saturation of the noise itself is NOT modelled: the
    // drive at pin 2 depends on Tr21's factory-selected amplitude and
    // bandwidth and on VR32's position, none of which the sources fix, and
    // the 4 Vp-p anchor bounds only the C41-filtered pin-6 voltage, not the
    // broadband OTA current behind it (OQ-16; a TP8 crest-factor capture
    // would settle it).
    struct CircuitDerivedNoiseLevelProfile
    {
        // The NOISE LEVEL hold rides the same 0..+10 V converter branch as
        // the resonance hold (p. 8): byte 127 -> code 4064 -> 10.026514 V.
        static constexpr float controlFullScaleVolts =
            CircuitDerivedResonanceProfile::controlFullScaleVolts;
        // Anchored standoff under the hold. p. 18 section 3 adjusts VR34
        // "VCA BIAS" for +0.25...+0.27 V at TP7 with the D/A forced to 0 V;
        // p. 13 takes VR34 through R127 470 kOhm into IC27b, whose output is
        // TP7 and feeds demux IC26, whose channel 8 is the NOISE LEVEL hold
        // (IC21/22 pin 14). So the hold stands at +0.26 V at byte 0, and the
        // onset below is measured from there (see VoiceVcaControlLaw).
        static constexpr float holdStandoffVolts = 0.26f;
        // Nominal silicon emitter-junction drop, the same prior the
        // resonance profile uses. The real Tr22 knee is soft -- Vbe is
        // nearer 0.45...0.5 V at the microampere control currents just
        // above onset -- so the hard 0.6 V corner is the nominal prior, not
        // a measured knee.
        static constexpr float junctionVolts =
            CircuitDerivedResonanceProfile::onsetVolts;
        static constexpr float r115Ohms = 10.0e3f;         // p. 13 R115
        static constexpr float vr32Ohms = 100.0e3f;        // p. 13 VR32 100KB
        static constexpr float r114Ohms = 2.2e6f;          // p. 13 R114
        static constexpr float negativeRailVolts = 15.0f;  // p. 13 -15 V
        // R114 pulls the emitter node towards -15 V from one junction drop
        // above ground: (15 + 0.6) V / 2.2 MOhm = 7.09 uA. The series
        // resistance must supply that before Tr22 conducts at all.
        static constexpr float pullDownAmps =
            (negativeRailVolts + junctionVolts) / r114Ohms;
        // VR32 is the p. 19 section 9 NOISE LEVEL trimmer, adjusted for
        // 4 Vp-p at TP8, so its position is set by Tr21's factory-selected
        // amplitude rather than by the notes: a louder Tr21 means a larger
        // Rs and a larger deadband. VR32 at zero: R115 alone, the smallest
        // deadband the drawn circuit can produce. An end-stop is the least
        // likely installed state but the one that never overstates the
        // deadband; mid-travel (60 kOhm,
        // 1.025 V onset, travel 0.0763) is the natural second candidate and
        // the maximum (110 kOhm, 1.380 V, travel 0.1117) the ceiling. If
        // the BA662 inherits its BA6110 sibling's 0.5 mA control-current
        // ceiling, the full-level current (10.29 V - 0.6 V) / Rs - 7.09 uA
        // needs Rs >= 19.1 kOhm and the floor would move to 0.735 V (travel
        // 0.0475); not adopted, it is a sibling-part figure.
        static constexpr float trimSeriesOhms = r115Ohms;
        // 0.6709 V at the floor; bracket to 1.380 V at VR32's maximum.
        static constexpr float onsetVolts =
            junctionVolts + trimSeriesOhms * pullDownAmps;
        // 0.04098 of the converter's travel at the floor; bracket
        // 0.0410...0.1117. First conducting stored byte is 6.
        static constexpr float onsetTravel =
            (onsetVolts - holdStandoffVolts) / controlFullScaleVolts;
        // Normalises the conducting span to unity at full travel; a
        // multiply in the per-sample path instead of a division.
        static constexpr float spanReciprocal = 1.0f / (1.0f - onsetTravel);

        // Linear above the onset, zero below, unity at full travel.
        [[nodiscard]] static float drive(float dacFraction) noexcept;

        // Roland's module-board legend (p.12) names the PNP 2SA1015-Y/GR;
        // p.13 draws this grounded-base stage. Use the same manufacturer-
        // typical prior as the nominal chorus followers: beta=200 and
        // Vbe=0.61 V at25 C. Their first input follower's independent DC
        // resistor solve (44k/22k/44k/10k, +15 V, both Vbe=0.61) gives
        // Ic=0.6509655627366167 mA; that anchors Is here without fitting a
        // new onset. It is a circuit-derived nominal coordinate, not an
        // original Tr22 measurement. Toshiba's p.2 forward-junction plot
        // and hFE curve support the part class, not a Y/GR population mean.
        // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=12
        // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=13
        // https://media.digikey.com/PDF/Data%20Sheets/Toshiba%20PDFs/2SA1015.pdf#page=2
        // Is = Ic_ref/expm1(Vbe_ref/Vt), Ic=Is*expm1(Ve/Vt),
        // Ie=Ic/alpha, alpha=beta/(beta+1). At the emitter:
        // (Vhold-Ve)/Rs = (Ve+15)/R114 + Ie.
        // This exponential law extrapolates the nominal prior down to the
        // microampere knee. Installed Is, beta, VR32 and Tr21's selected
        // amplitude remain unidentified. Keep the declared 25 C condition:
        // varying Vt alone would omit Is(T), whose law is not calibrated.
        static constexpr double junctionReferenceKelvin = 298.15;
        static constexpr double junctionThermalVolts =
            1.380649e-23 * junctionReferenceKelvin / 1.602176634e-19;
        static constexpr double junctionBeta = 200.0;
        static constexpr double junctionReferenceVbe = 0.61;
        static constexpr double junctionReferenceCollectorAmps =
            0.6509655627366167e-3;
        static constexpr int junctionTableSteps = 4096;
        [[nodiscard]] static double junctionCollectorCurrent(double holdVolts) noexcept;
        [[nodiscard]] static const std::array<float, junctionTableSteps + 1>&
            junctionDriveTable();
        [[nodiscard]] static float junctionDrive(float dacFraction) noexcept;
    };

    // The two-term generalized algebraic soft clip used by VCF saturation is
    // `algebraicSoftClipDenominator` in YouKnowChorus.h. The output summer
    // fits the same curve with a fixed exponent of eight; its hot path spells
    // that case as multiplies and square roots instead of general pow. The
    // BBD's constrained quadratic variant and table live in Chorus.cpp.

    // Where the transconductor's own control current stops following the
    // anti-log converter. An AS3109 teardown reports the internal control
    // current saturating at 700 uA -- the physical origin of the upper knee,
    // and consistent with Roland's published 50 kHz top.
    //
    // That current does not by itself produce the figure below, and this
    // comment used to say it did. On the C = 240 pF the cascade above solves
    // with, and the H = 6.37 V span it solves in, Ig / (2 pi C H) is
    // 72.9 kHz. The same 700 uA the cascade comment reads as 8.9 MHz ahead of
    // the 560/68560 divider lands at 8.9 MHz * 0.0081680 = 72.9 kHz behind it;
    // the two figures carried here stood in a ratio of 139 where that divider
    // is 122.43. 64 kHz is instead what the same equation returns on 270 pF --
    // the Open80017a reconstruction's integrator value, not the service
    // circuit's -- or what 614 uA returns on 240 pF. Which of those the number
    // came from is not recorded.
    //
    // The constant is deliberately NOT changed here. The exponent below was
    // fitted to a measured code-to-frequency curve with this ceiling already
    // standing, so the pair moves together or not at all, and the 248 Hz
    // self-oscillation anchor pins absolute cutoff either way. What changes is
    // its classification: voiced, and no longer presented as derived from
    // 700 uA on 240 pF.
    //
    // It is NOT bracketed by 64.8 kHz and 72.9 kHz, as this comment used to
    // say. That bracket's lower end rests on 270 pF, which is the Open80017a
    // reconstruction's integrator value; `poleCapacitorFarads` below records
    // 240 pF as Anchored and gives the reasons, so offering the 270 pF branch
    // as a live alternative contradicted the same file. The honest residue is
    // that 64 kHz has no recorded derivation at all: on the settled 240 pF it
    // implies 614 uA, which is neither the teardown's 700 uA nor any other
    // figure the sources carry. Refitting the pair belongs to OQ-18.
    //
    // The shape is the generalized algebraic clip above, shared with the
    // output summer and the BBD write: numerically linear through the whole
    // musical range and bending only as the current approaches its limit.
    // The exponent is the one free parameter, fitted to a measured
    // code-to-frequency curve for a real voice card; a single pole (the
    // exponent at one) cannot describe that knee, and the revision that used
    // one left the model up to 143 cents flat around a 16 kHz cutoff.
    //
    // Like other shared component limits this is a property of the part, so it
    // applies at every Unit Character setting. Gating it left the "calibrated
    // reference" with a filter that kept tracking the exponential law past the
    // point the transconductor can follow it, 292 cents sharp near the top.
    static constexpr float vcfControlSaturationHz = 64000.0f;
    static constexpr float vcfControlSaturationExponent = 1.7f;

    // Complete default-profile cutoff after the compatibility profile's
    // frequency correction and the transconductor's control-current
    // saturation. The nominal profile caps the pole at 50 kHz; the optional
    // serviced-card profile permits 72.9 kHz to retain its measured ultrasonic
    // fundamentals. Both render paths additionally enforce 0.45*internalRate.
    [[nodiscard]] static float vcfEffectiveCutoffHz(float counts,
                                                    float feedback,
                                                    int referenceCard = -1) noexcept;

    // Retained cutoff boundary calibration in accumulator counts. The source
    // frequency table infers -4.64, +23.31 and -4.48 cents of excess at physical
    // DAC codes 1024, 2048 and 3072 from sparse V4 measurements of serviced
    // #439522 with replacement VCF/VCA cards; see the pinned source beside
    // the definition. This does not identify the shared ladder's voltage INL
    // independently of the downstream filter. The offsets persist in the
    // held target. The legacy profile scales them by Unit Character; the
    // approved serviced-card fit retains fixed strength 1.
    [[nodiscard]] static float vcfConverterCarryCounts(float counts) noexcept;

    [[nodiscard]] static float envelopeAttackSeconds(float panelPosition) noexcept;
    [[nodiscard]] static float envelopeDecaySeconds(float panelPosition) noexcept;
    [[nodiscard]] static float envelopeReleaseSeconds(float panelPosition) noexcept;
    [[nodiscard]] static float lfoRateHz(float panelPosition) noexcept;
    [[nodiscard]] static float lfoDelaySeconds(float panelPosition) noexcept;
    [[nodiscard]] static float portamentoSeconds(float panelPosition) noexcept;

    // The PORTAMENTO control is a physical divider before it is a byte:
    // a 50KB linear track across +5 V whose wiper reaches the slave CPU's
    // AN1 through the on/off switch, against R16 47 kOhm to ground (Service
    // Notes p. 16 bender-board read, 2026-08-20). Wiper travel x therefore
    // lands at x*R_L / (R_L + x*(1-x)*R_T) of the ADC's full scale -- 0.395
    // at half travel -- and the knob's taper is the loaded pot's, not a
    // linear byte ramp. These map between knob travel and that ADC
    // fraction; the raw-code-addressed laws above stay byte-exact and
    // unchanged. Switch-open Off is the pulled-down raw 0 the recurrence
    // already treats as immediate, so travel 0 still means Off.
    [[nodiscard]] static float portamentoTravelAdcFraction(
        float travel) noexcept;
    [[nodiscard]] static float portamentoTravelForAdcFraction(
        float fraction) noexcept;

    // Hash-matched B-2 coefficient laws. These functions reproduce the
    // observable 0..127 behaviour without embedding the ROM or a coefficient
    // table dump in the project.
    [[nodiscard]] static std::uint16_t envelopeAttackIncrement(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint16_t envelopeDecayReleaseMultiplier(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint16_t lfoRateIncrement(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint16_t lfoDelayFadeIncrement(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint8_t portamentoIncrement(
        float panelPosition) noexcept;

    enum class ConverterDestination : std::uint8_t
    {
        Resonance, CommonVca, Sub, Pitch, Pwm, Vcf, VoiceVca, Noise
    };
    struct ConverterWrite
    {
        ConverterDestination destination;
        int voice; // -1 for a shared destination, otherwise 0..5.
    };
    static constexpr std::size_t converterWritesPerPass = 23;
    [[nodiscard]] static const std::array<ConverterWrite,
                                          converterWritesPerPass>&
        converterWriteOrder() noexcept;
    enum class ConverterTimingProfile : std::uint8_t
    {
        NormalizedServiceChart,
        PhaseZeroDiagnostic,
        MeasuredChartGeometry,
        // Comparison-only partial reconstruction: chart anchors outside the
        // DCO train, instruction-count intervals inside it. Not serialised.
        FirmwareDcoNoInterrupt,
        // Executes one nominal B-2 control pass from explicit host snapshots.
        // No serial/ADC ISR entry, wire or pin propagation time is invented.
        // Returning mid-pass parameter changes wait for the next snapshot;
        // Voice On/Off keeps completed RAM writes and starts a new trace.
        FirmwareControlNoInterrupt,
        FirmwareSerialReplay
    };
    // NormalizedServiceChart is an explicit compatibility/product profile: it
    // preserves the chart's sequential writes across one pass without claiming
    // exact physical timestamps. PhaseZeroDiagnostic is the minimal-evidence
    // comparison in which only ordinal order remains. MeasuredChartGeometry
    // carries the 2026-08-20 pixel measurement of the p. 8 D/A & S/H timing
    // chart itself (three slot-width classes on a 10:7:5 drafting grid,
    // rebased from the chart's NOISE-first origin to this queue's
    // RESONANCE-first ordinal 0): drawn-artwork proportions, deliberately
    // non-uniform, still not hardware timestamps -- the figure is drafting,
    // not a capture. Since 2026-09-04 it is what the plug-in and the demo
    // renderer select, chosen by ear over the normalised placement
    // (decisions.md). The engine's own default stays NormalizedServiceChart
    // so every frozen fingerprint and ordinal-gap fixture keeps testing the
    // reference grid -- the same split the VCF solver ladder uses -- and a
    // selection is consumed by the next reset/prepare, never mid-pass.
    [[nodiscard]] static std::array<double, converterWritesPerPass>
        converterEventPhases(ConverterTimingProfile profile) noexcept;
    // B-2 0493 -> next 0493, at the nominal 4 MHz CPU-state rate, excluding
    // interrupts. pitchHighByte is the *next* voice's unsigned 8.8 word high
    // byte before the table clamp. The next voice owns the reset/clamp cost.
    [[nodiscard]] static constexpr int firmwareDcoInterWriteStates(
        bool nextVoiceReset, std::uint8_t pitchHighByte) noexcept
    {
        return 867 + (nextVoiceReset ? 106 : 0)
            + (pitchHighByte <= 47 ? 12 : pitchHighByte >= 151 ? 26 : 0);
    }
    // Entry 02EC through the first loadDac ORI PA. Only HOLD branches here;
    // these also predict a next-pass inhibit inside the preceding audio interval.
    [[nodiscard]] static constexpr unsigned firmwareFirstConverterInhibitStates(bool hold) noexcept
    { return hold ? 129u : 111u; }
    // Selects the profile reset()/prepare() install, so a comparison profile
    // can drive the complete shipping signal path (the A-Z rules forbid
    // offline approximations). Mid-pass switching is deliberately
    // unsupported: the phases are pass-relative coordinates and moving them
    // under a running pass would invent an event discontinuity no hardware
    // has, so a selection takes effect at the next reset()/prepare().
    void selectConverterTimingProfile(ConverterTimingProfile profile) noexcept;
    // Diagnostic replay of already-decoded B-2 command service boundaries.
    // Select before reset/prepare; requires FirmwareControlNoInterrupt. Ordinary
    // keyboard note APIs and automatic assigner rescans are bypassed in this
    // mode. The caller supplies the ordered service times; no MIDI wire, RXB,
    // interrupt-entry or handler-execution duration is synthesized. All six
    // cards still divide the same clock. The existing boundary policy first
    // finishes an already-DI-protected PIT store without inventing its elapsed
    // ISR duration; that old store may change OUT/sub state. The new command
    // preserves capacitor voltage and requests any new reset through the later
    // traced PIT path. It does not assign a new random or per-card pitch phase.
    void selectVoiceBoardCommandReplay(bool enabled) noexcept
    { voiceBoardCommandReplayRequested_ = enabled; }
    [[nodiscard]] bool serviceVoiceBoardNoteOn(int card, int boardPitchByte) noexcept;
    [[nodiscard]] bool serviceVoiceBoardNoteOff(int card) noexcept;
    // Comparison only. Configure before prepare; caller owns the immutable
    // schedule through the entire engine lifetime. Times are completed RXB-byte
    // events in 4 MHz CPU states from reset, not assigner or wire-start times.
    // Call setParameters before prepare and keep host panel controls static during
    // replay; normal8E..A2 parameter bytes change actual CPU/bus state. RANGE
    // applies at the fractional PF completion without resetting capacitor charge.
    // IC40 commits at the later3000 store; existing saw/HPF/chorus audio solvers
    // consume that latch at the containing internal endpoint (at most one
    // interval of grid uncertainty), not at the serial payload or its earlier
    // FF46 RAM store.
    // Raw ADC bytes/configuration are static; panel RAM is seeded once on reset.
    // Host note/sustain assignment is bypassed. Reset replays from time zero;
    // an oversampling-rate transition preserves CPU time, RAM and pending work.
    // PIT STAX events commit at completion, seven CPU states after the older
    // comparison's start anchors; DAC ANI events retain their start convention.
    struct FirmwareSerialReplayConfiguration {
        FirmwareAdcTrace::Inputs inputs {{132, 0, 255, 0, 0, 0, 0, 0}};
        FirmwareSerialTrace::Configuration cpu {};
        // Phase/ANM/mask/request/IE initialization at time zero. CR contents
        // are initialized from inputs for that ANM bank, not copied from here.
        FirmwareAdcTrace::Peripheral initialAdc {};
        Span<const FirmwareSerialTrace::ByteReady> schedule {};
        // Alternative to the caller-owned immutable schedule. Append ready
        // bytes before rendering the interval that contains them. This is a
        // bounded comparison input, not a host-MIDI-to-wire timing policy.
        bool streaming = false;
    };
    [[nodiscard]] bool configureFirmwareSerialReplay(
        const FirmwareSerialReplayConfiguration&) noexcept;
    static constexpr std::size_t firmwareSerialStreamingCapacity = 1024;
    // Audio-thread only, after prepare(). The entire append is atomic: wrong
    // mode, unsorted/late timestamps or insufficient capacity return false.
    // Bytes at state zero are accepted before the first render; afterwards
    // they must lie strictly after the CPU's already-completed integer time.
    // Equal timestamps within/between queued batches retain arrival order.
    // Reset clears the queue; quality-rate changes retain it and CPU time.
    // Never retains caller memory or allocates. Configuration.streaming
    // requires an empty immutable schedule; no two-source merge is inferred.
    [[nodiscard]] bool appendFirmwareSerialBytes(
        Span<const FirmwareSerialTrace::ByteReady>) noexcept;
    [[nodiscard]] std::size_t pendingFirmwareSerialBytes() const noexcept
    { return firmwareSerialStreamCount_; }
    [[nodiscard]] const FirmwareSerialTrace::State& firmwareSerialState() const noexcept
    { return firmwareSerialState_; }
    [[nodiscard]] const FirmwareSerialTrace::Events& firmwareSerialEvents() const noexcept
    { return firmwareSerialEvents_; }
    [[nodiscard]] FirmwareSerialTrace::Status firmwareSerialStatus() const noexcept
    { return firmwareSerialStatus_; }
    [[nodiscard]] double firmwareSerialAudioStates() const noexcept
    { return firmwareSerialAudioStates_; }

    [[nodiscard]] bool firmwareControlTraceValid() const noexcept
    { return firmwareControlTraceValid_; }
    [[nodiscard]] std::uint32_t firmwareControlPassStates() const noexcept
    { return firmwareControlTrace_.states; }


    // Comparison-only, before prepare(): solve the literal C14/IC3/HPF
    // network with an explicit finite switch resistance (50..1000 ohms).
    // This supersedes the separate C14/HPF approximation. No installed
    // Ron or signal-dependent switching law is implied; host state is unchanged.
    bool configureHighPassSwitch(double onResistanceOhms) noexcept;

    // Output calibration is a product convention, not a JUNO-106 voltage.
    // One internal unit is still the established 2.6 V model coordinate used
    // to drive the chorus. Choosing this provisional reference makes the new
    // -18 dBFS RMS boundary exactly unity and therefore preserves sessions.
    static constexpr float internalVoltsPerUnit = 2.6f;
    // The chorus refers its explicit recovered-wet-line product normalization
    // to the same coordinate and has to name it locally, so the two cannot be
    // allowed to drift apart.
    static_assert(Chorus::nodeVoltsPerUnit > 0.0f
                      && Chorus::nodeVoltsPerUnit == internalVoltsPerUnit,
                  "the chorus and the engine disagree about the node volt scale");
    static constexpr float minus18DbfsAmplitude = 0.125892541f;
    // How much of the digital range the product actually uses, in decibels
    // above the strict analogue-ceiling convention below.
    //
    // Until 2026-09-04 digital full scale was the output summer's own
    // clipping asymptote and nothing else. That is the most defensible
    // ceiling a model can pick -- it invents no limit the circuit does not
    // have -- but it is a headroom policy, not a loudness one, and it left
    // this instrument about 19 dB quieter than a peer JUNO-106 emulation
    // measured on the same patch and notes (KR-106 at its own default:
    // -17.5 dBFS RMS; this engine at maximum volume: -36.2). A real 106 only
    // approaches that rail when driven hard, so ordinary patches sat 22 dB
    // below full scale and the plug-in read as broken beside other
    // instruments.
    //
    // Output calibration is explicitly a product convention rather than a
    // JUNO-106 voltage (see internalVoltsPerUnit), so this is a product
    // decision and not an evidence one. The figure is not chosen by taste
    // either, and the first attempt got it wrong in a way worth recording.
    // Sizing it against the FACTORY BANK's own peak headroom gives 8.5 dB,
    // because the bank's presets carry their own VR1 attenuation -- but the
    // instrument's headroom is not the bank's. A six-voice chord with saw,
    // pulse and sub on and both VCA LEVEL and VOLUME at maximum, which is
    // ordinary playing rather than an extreme, peaks 3.0 dB below full scale.
    // That, not the bank, is the binding constraint: an instrument that
    // clips when a player holds a chord with the volume up has traded one
    // defect for a worse one. 2.5 dB leaves that chord at -0.51 dBFS and the
    // loudest factory preset at -7.04, comfortably inside the -1 dBFS
    // contract the bank is audited against.
    //
    // This closes 2.5 dB of an 18.7 dB gap and no more. The rest of that gap
    // is not headroom this instrument has: the peer runs its own output hot
    // enough that its mixed patches measure +10.7 dBFS, i.e. it overflows
    // full scale and relies on the host to pull it back. Following it there
    // is a product decision this constant deliberately leaves unmade.
    //
    // It is a pure post-clip output scalar -- applied after outputSummerClip
    // and after every modelled nonlinearity -- so no timbre, no saturation
    // point and no headroom relationship inside the instrument moves with it.
    // What does move is every session's loudness, which is why it landed in
    // the unreleased 1.1.0 rather than in a patch release.
    static constexpr float outputLevelPolicyDb = 2.5f;
    static constexpr float outputLevelPolicyGain = 1.33352143f;  // 10^(2.5/20)
    static constexpr float compatibilityOutputReferenceRmsVolts =
        internalVoltsPerUnit * minus18DbfsAmplitude;
    [[nodiscard]] static float outputReferenceGain(float referenceRmsVolts) noexcept;

    // IC6's loaded output swing stops inside its +/-15 V supply rails. With no
    // installed-unit capture, 13.5 V is a provisional model asymptote: about
    // 0.4 V below the datasheet's 25 C typical curve at the traced 8.22 kOhm
    // midband load. It is not a guaranteed part limit or a supply-rail value.
    // As a shared output-stage policy rather than a per-unit tolerance, it
    // applies at every Unit Character setting including zero.
    //
    // The shape is the generalized algebraic clip above, already used for the
    // VCF saturation and the BBD write, rather than a tanh. A tanh has no
    // linear region at all: its distortion rises as (V/asymptote)^2 from the
    // first millivolt, which put roughly 0.3% third harmonic on every sample
    // at an ordinary 2.6 V node swing. A few volts is well inside the TA75558S
    // datasheet's typical loaded-swing envelope, but it supplies no THD row.
    // The provisional high exponent keeps the model numerically linear there;
    // OQ-05 still owns the installed low-level distortion, knee and swing.
    static constexpr float outputSummerSwingAsymptoteVolts = 13.5f;
    static constexpr float outputSummerClipExponent = 8.0f;
    // Toshiba's era-correct TA75558P/S/F table specifies 1.0 V/us typical at
    // +/-15 V, 25 C, unity gain and a 2 kOhm load, with no guaranteed limit.
    // Use that value as the nominal shared-IC6 policy; the installed 8.22 kOhm
    // load and inverting gains still need an OQ-05 capture.
    // https://datasheet.datasheetarchive.com/originals/scans/Scans-99/DSAIHSC000102822.pdf#page=3
    static constexpr float outputSummerSlewRateVoltsPerSecond = 1.0e6f;
    // The same table gives 3 MHz typical gain-bandwidth. IC6a/b are inverting
    // summers with 100 kOhm feedback and simultaneous 47 kOhm dry / 39 kOhm
    // wet input legs while Tr11/12 conduct: noise gain 1 + 100k/(47k || 39k).
    // Their ideal-open series state leaves only 1 + 100k/47k. The resulting
    // closed-loop pole is well above the audio band, but retaining it prevents
    // the otherwise ideal summer from passing unlimited ultrasonic energy
    // into the output coupling network. This is two one-pole updates per
    // internal frame, not an oversampling-domain expansion.
    static constexpr float outputSummerGainBandwidthHz = 3.0e6f;
    static constexpr float outputSummerFeedbackOhms = 100000.0f;
    static constexpr float outputSummerDryInputOhms = 47000.0f;
    static constexpr float outputSummerWetInputOhms = 39000.0f;
    [[nodiscard]] static constexpr float outputSummerBandwidthHz(
        bool wetConnected = true) noexcept
    {
        if (!wetConnected)
            return outputSummerGainBandwidthHz
                 / (1.0f + outputSummerFeedbackOhms / outputSummerDryInputOhms);
        const float parallelInput =
            outputSummerDryInputOhms * outputSummerWetInputOhms
            / (outputSummerDryInputOhms + outputSummerWetInputOhms);
        const float noiseGain = 1.0f + outputSummerFeedbackOhms / parallelInput;
        return outputSummerGainBandwidthHz / noiseGain;
    }
    // Johnson-Nyquist noise of the independently identifiable resistor
    // groups downstream of the voice bus: IC6 feedback, dry input, wet input,
    // the R54/R57 output series legs, and the loaded VR1/output network. The
    // first three are referred to IC6's output; the last two reduce to the
    // passive wiper network's Thevenin resistance. R64/R65 then add 2.2 kOhm
    // per jack; their noise survives even with the volume wiper grounded.
    // 25 C is the TA75558 datasheet condition used by the adjacent slew/GBW
    // anchors.
    // Boltzmann constant (exact SI value):
    // https://physics.nist.gov/cgi-bin/cuu/Value?k
    // Roland resistor designators/values, Service Notes pp. 14-15:
    // https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15
    static constexpr float outputNoiseTemperatureKelvin = 298.15f;
    static constexpr float boltzmannConstant = 1.380649e-23f;
    [[nodiscard]] static float outputSummerResistorNoiseDensity(
        bool wetConnected = true) noexcept;
    [[nodiscard]] static float outputWiperNoiseResistance(
        float volumePosition) noexcept;
    [[nodiscard]] static float outputJackNoiseResistance(
        float volumePosition) noexcept;
    [[nodiscard]] static float outputSummerClip(float value) noexcept;

    // Digital full scale follows the provisional model asymptote through the
    // volume wiper at its loudest setting. Mapping 0 dBFS lower would add a
    // second digital ceiling below the current analogue policy; this is not a
    // claim that every installed IC6 reaches 13.5 V (OQ-05).
    //
    // The bound is the steady-state one. Output coupling can overshoot it,
    // and outputLevelPolicyGain deliberately adds digital gain above this
    // rail mapping. Hot mixed chords and Unison can exceed full scale; a
    // historical sampled peak is not a bound on every patch and note history.
    // This returns the historical boundary including outputLevelPolicyGain.
    // With enableVoiceVcaServiceGain, process() additionally divides it by
    // VoiceVcaSignalLaw::serviceGain() after all physical output stages, and
    // always by the configured oscillator level scale. Recovering a physical
    // noise voltage from rendered PCM must undo all three.
    [[nodiscard]] static float outputBoundaryGain() noexcept;

    // In the supplied hash-matched B-2 image, stored continuous controls are
    // seven-bit bytes: b<<7 in the 14-bit working domain, followed by b<<5 at
    // the physical 12-bit converter after two low bits are discarded.
    static constexpr std::uint16_t envelopePeak = 0x3fffu;
    [[nodiscard]] static std::uint16_t storedControlAlignedWord(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint16_t storedControlDacCode(
        float panelPosition) noexcept;
    [[nodiscard]] static std::uint16_t envelopeAttackLevel(
        std::uint16_t level, std::uint16_t increment) noexcept;
    [[nodiscard]] static std::uint16_t envelopeDecayLevel(
        std::uint16_t level, std::uint16_t sustain,
        std::uint16_t multiplier) noexcept;
    [[nodiscard]] static std::uint16_t envelopeReleaseLevel(
        std::uint16_t level, std::uint16_t multiplier) noexcept;
    // The recurrence retains all 14 state bits, but the physical 12-bit DAC
    // receives E>>2. This is the ENV-mode voice-VCA coordinate, normalized
    // on DAC code 4095. VCF summing instead retains all fourteen RAM bits.
    [[nodiscard]] static float envelopeDacFraction(
        std::uint16_t level) noexcept;

    // Inverses of the laws above. The panel travel is what the plug-in stores,
    // but what it *displays* is the value the circuit produces, so a host
    // letting someone type "1.00 kHz" needs a way back to the travel that
    // produces it. Without these the typed number would be read as travel.
    [[nodiscard]] static float panelPositionForAttack(float seconds) noexcept;
    [[nodiscard]] static float panelPositionForDecay(float seconds) noexcept;
    [[nodiscard]] static float panelPositionForRelease(float seconds) noexcept;
    [[nodiscard]] static float panelPositionForLfoRate(float hertz) noexcept;
    [[nodiscard]] static float panelPositionForLfoDelay(float seconds) noexcept;
    [[nodiscard]] static float panelPositionForPortamento(float secondsPerOctave) noexcept;
    [[nodiscard]] static float panelPositionForCutoff(float hertz) noexcept;
    // B-2 doubles the stored seven-bit PWM byte, multiplies it by either
    // 0x3fff (manual) or the raw bipolar 0x2000 +/- LFO accumulator, subtracts
    // that product from 0x3fff and presents the upper twelve bits to the DAC.
    // The two analogue calibration anchors are that DAC code 0x0fff gives the
    // printed +6 V / 50% state, while code zero is the printed -0.8 V pulse-off
    // state. The printed 95% falls near byte 101 and the factory bank's pot
    // stopped at 105 (pwmDacVolts); raw SysEx bytes above that physical
    // travel deliberately retain the firmware's overrange and can pin the
    // comparator high.
    [[nodiscard]] static std::uint16_t pwmDacCode(
        float panelPosition, PwmSource source, std::uint16_t lfoAccumulator,
        bool positivePolarity) noexcept;
    [[nodiscard]] static float pwmDacVolts(std::uint16_t code) noexcept;
    // The loaded PWM pot's full travel stores pwmPanelTopByte, the factory
    // bank's highest PWM byte (pwmDacVolts), and the plug-in's PWM slider
    // ends there too. Patches, SysEx and this engine keep the whole seven-bit
    // byte; the plug-in holds a byte above the pot's reach at its top.
    static constexpr int pwmPanelTopByte = 105;
    static constexpr float pwmPanelTopPosition =
        static_cast<float>(pwmPanelTopByte) / 127.0f;
    [[nodiscard]] static float pwmDutyCycle(float controlVolts) noexcept;
    // The optional second argument exposes pitch-slew and card-current changes
    // of the physical ramp used by that same comparator. A scale of one is the
    // calibrated nominal 12 Vpp ramp.
    [[nodiscard]] static float pwmDutyCycle(float controlVolts,
                                            float rampAmplitudeScale) noexcept;
    // The same law with the +6 V / 50 % floor placed where a card's own
    // threshold puts it: updatePulseComparator forms each threshold as the
    // shared hold plus a per-card offset, so the hold's 6 V ceiling lands at
    // 6 V + that offset for the card, not at 6 V.
    [[nodiscard]] static float pwmDutyCycle(float controlVolts,
                                            float rampAmplitudeScale,
                                            float holdCeilingVolts) noexcept;
    // The ramp's constant-current rising segment: 0..1 across the rise and
    // -1..+1 out. The reset that follows it is a straight fall back to the
    // negative rail over the remainder of the cycle.
    [[nodiscard]] static float rampSegmentVoltage(float risePosition) noexcept;
    // Comparator edge positions within a cycle, as fractions of the period.
    [[nodiscard]] static float pulseRisePhase(float duty,
                                              float resetFraction) noexcept;
    [[nodiscard]] static float pulseFallPhase(float duty,
                                              float resetFraction) noexcept;
    // The voice amplifier's control law. The BA662 is current-controlled and
    // Roland draws no intentional volts-per-decade converter in this path. A
    // grounded-base stage outside the module makes the control current
    // (Service Notes p. 13, VCA GAIN group):
    //
    //   VCA CV (0..+10 V from the S/H) -> R106 10k -> node (C58 0.1 uF to
    //     ground) -> R105 22k -> Tr20 emitter, base grounded,
    //     collector = pin 11 VCA CONT
    //
    // KCL on that emitter, with the base grounded, is the whole law:
    //
    //   Ie * R + Vt * ln(1 + Ie / Is) = V_cv,   R = R106 + R105 = 32 kOhm
    //
    // Normalised on y = Ie * R / Vt and v = (V_cv - V_knee) / Vt it reads
    // y + ln y = v (the Wright omega function). Below the knee y -> e^v, the
    // 60 mV/decade exponential tail; above it y = v - ln v + ..., lagging the
    // idealised (V_cv - V_be) / R straight line by Vt * ln y -- 26 mV per
    // e-fold of current, 154 mV at full scale -- because V_be keeps rising
    // with current. Is and the anchored +0.26 V standoff cancel in the
    // normalised law; only Vt over the converter span and the knee position
    // survive. Anchored topology and resistors, derived law, voiced knee
    // (see `turnOn`). What is still not measured is where that knee sits and
    // the BA662's own gm-versus-I_abc below about 10 uA (OQ-19).
    //
    // gain() solves the grounded-base junction law.
    //
    // A published teardown infers the opposite -- "the envelope generators are
    // linear and generated by the CPU, so the VCA response must be
    // exponential". That is an inference; the schematic is a drawing, and it
    // wins. Whether the firmware pre-shapes the envelope DAC data is a
    // separate question and is not assumed here.
    struct VoiceVcaControlLaw
    {
        // ENV and GATE can reach code 4095; stored RESO/VCA LEVEL sliders
        // stop at 4064. Keep the envelope's existing code/4095 coordinate,
        // but assign it the voltage span of the code it actually represents.
        static constexpr float controlFullScaleVolts = static_cast<float>(
            ControlDac::positiveSpanVolts(ControlDac::maximumCode));
        // 150 mV of envelope travel above the control rail's anchored
        // operating point, normalised on the converter's 10 V span.
        // Service Notes pp. 18-19 adjust VR34 (10KB) for +0.25...+0.27 V at
        // TP7 with the D/A forced to 0 V, and p. 13 puts VR34's injection
        // through R126/R127 into distribution amplifier IC27b, whose output
        // is TP7 and feeds the VCA-group demux IC26 -- so the per-voice VCA
        // control rail already stands at about +0.26 V at envelope zero. The
        // reconstruction's ~150 mV no-current region is the result of
        // "following the tuning instructions in the Juno 106" on atosynth's
        // reconstructed circuit -- the post mentions both simulating and
        // bench testing and names no unit, simulator or instrument
        // (http://atosynth.blogspot.com/2019/01/juno-filter-vca-and-resonance-cv.html)
        // -- so it sits on top of that trimmed standoff, which is the
        // coordinate this constant is expressed in. The standoff
        // is anchored; the 150 mV itself remains the surviving voiced free
        // parameter and OQ-19's sweep owns it. Do not add the +0.26 V again
        // as a separate offset -- it is already the adjusted state. The RES
        // CV hold on the same IC26 branch carries the same standoff;
        // `CircuitDerivedResonanceProfile::standoffVolts` subtracts it from
        // that path's junction onset.
        //
        // Convention under the exact law: v = 0 (control = turnOn) is where
        // y + ln y = 0, y = Omega = 0.5671 (Ie = 0.461 uA, -56.5 dB re full
        // scale), i.e. the law's sub-knee exponential asymptote coincides
        // with the former softplus's, so this constant keeps meaning what it
        // meant -- the 60 mV/decade tail position the tests pin. The
        // alternative reading "Ie * R = Vt at the turn-on" would lift the
        // whole deep tail by e (+8.7 dB) and push the worst card offset's
        // gain above `silenceGain`; it was rejected for that. This mapping is
        // a stated convention, not a derivation. Implied by it, for
        // documentation only: Is = (Vt / R) * exp(-(0.26 + 0.015 * 9.92) / Vt)
        // = 1.2e-13 A, and Vbe is about 0.564 V at full-scale 306 uA, a
        // plausible small-signal PNP figure and nothing more.
        // Preserve the existing voiced knee in VOLTS while correcting the
        // envelope's full-scale span. This is a coordinate correction, not
        // a new transistor fit. Preserve the original float-rounded coordinate.
        static constexpr double turnOnVolts = static_cast<double>(0.015f)
            * 9.921875; // Historical code4064 coordinate: preserve this prior.
        static constexpr float turnOn = static_cast<float>(
            turnOnVolts / controlFullScaleVolts);
        // Below this the modelled leakage is more than 95 dB down, so the
        // model returns an exact zero rather than a denormal tail. Product
        // policy, not a measured off-isolation figure.
        static constexpr float deadband = 0.001f;
        // What the block-processing loop treats as a shut amplifier when it
        // decides a voice may be retired. Product policy: set above the gain at
        // the largest modelled control offset a card can present -- 0.008 at the
        // Unit Character ceiling -- which is 75 dB down, so a voice cannot idle
        // forever above the threshold and block a deferred quality change. A
        // real card can retain input-offset thump after calibration, but its
        // unmeasured residual is not synthesized by the nominal model.
        static constexpr float silenceGain = 3.0e-4f;

        // The exact law, read from a table built once in prepare(): entry i
        // is the control i / tableSteps, so control 1 lands on the last entry
        // and gain(1) == 1 exactly. vcaControl is a slewed hold and is queried
        // off-grid; the grid is justified by its lerp error, about 0.01 dB
        // in the sub-knee tail (some ten entries per Vt) and under 0.002 dB
        // above the knee, not by any claim of exactness at each DAC code.
        static constexpr int tableSteps = 4096;
        [[nodiscard]] static float gain(float control) noexcept;
        [[nodiscard]] static const std::array<float, tableSteps + 1>&
        exactGainTable();
    };
    // The same amplifier's signal law. The BA662's input is an undegenerated
    // bipolar pair with no linearising diodes (Open Music Labs' reverse-
    // engineered BA662 schematic). The Rohm BA6110 DIP sibling *does* carry
    // "distortion reduction" diodes, so its datasheet corroborates only the
    // family law -- p. 4 prints Av = gm*Ro = Icontrol(mA)/52 mV * Ro, and
    // 0.2 % THD typ at Icontrol = 200 uA, VI = 5 mVrms, which a bare pair's
    // HD3 = u^2/12 reproduces -- not the absence of diodes. A bare pair has
    // the fixed shape I_out = I_tail * tanh(V_d / (2 V_t)), so the only thing
    // left to fix is how hard the service trim drives it, and that follows
    // from the output side alone:
    //
    //   I_tail(full control) = (V_cv,max - V_be) / (R106 + R105)
    //     V_cv,max = 10.026514 V (code 4064 on IC27b, including p.13's
    //     bias-network loading) plus the +0.26 V VR34 standoff it stands at
    //     (p. 18 s. 3; the coordinate VoiceVcaControlLaw::turnOn is in);
    //     R106 10k + R105 22k into grounded-base Tr20 (p. 13); nominal
    //     2SA1015-class V_be 0.62 V at about 0.3 mA; the BA662's pin-1
    //     control current mirrored 1:1 onto the tail. The equal 500 ohm
    //     mirror-emitter values are an inherited nominal prior; a surviving
    //     original-BA662 measurement has not been verified. AS662's diagram
    //     corroborates the topology with 400 ohm parts, not that value.
    //   ADJUSTMENT s. 6 VCA GAIN (p. 19; bank 3, hold C4, full sustain) sets
    //     VR27 for 6 Vp-p at TP8 = pin 10 VCA OUT, i.e. 3.0 V peak across
    //     the load, while TP19 (after C59, at VR27's hot end) carries s. 5's 4.8 Vp-p
    //     = 2.4 V peak self-oscillation sine of the same bank and key.
    //   I_out,peak = 3.0 V / R_load;  tanh(u_trim) = I_out,peak / I_tail.
    //
    // R_load is the R||C the 80017A module drawing (p. 9) shows on the VCA
    // BA662's output with no value printed. An independent measurement on
    // a de-potted original 80017A reads that resistor as 47k, its two input
    // shunts as 560 ohm and the VCA IN series resistor as 4.7k:
    // https://www.sounddoctorin.com/synthtec/roland/juno106.htm (8/6/2017).
    // The same account explicitly leaves the parallel capacitor UNKNOWN;
    // no capacitor value or resulting output pole is inferred here.
    // Roland's JUNO-6/JUNO-60 CPU BOARD p. 9 separately corroborates the
    // 47k load as R42 (without a capacitor), but uses different input parts:
    // R38 56k, VR4 20k, R40/R39 470 ohm. Open80017a also agrees at 47k.
    // Evidence class: original-module resistance measurement corroborated
    // by sibling documentation; the full loaded transfer remains OQ-19.
    //
    // Because VR27 fixes the output side, the pin-9 divider (VR27, R108 and
    // the module's internal 4.7k/560) cancels and u_trim refers straight to
    // the engine's vcaInput node: H = 2.4 V / u_trim. The shape is odd, so
    // C59/C14/C12 see no new DC; I_tail scales with the envelope while V_d
    // does not, so the compression is the same at every envelope level; and
    // the stored u_trim is solved at the settled card's service temperature.
    // After trimming the divider stays fixed: finishVoiceFilter applies
    // T_ref/T to its input, making H_ref*tanh(v*T_ref/(H_ref*T)). This changes
    // small-signal gain and distortion together while retaining the reference
    // saturation ceiling; neither H_ref nor the trim follows temperature.
    // The separately modeled Tr20 current is held at its reference condition.
    // Its V_be(T), saturation-current and knee changes remain uncalibrated;
    // this coupling implements the BA662 pair's conditional fixed-current
    // response, not the entire installed control chain's temperature law.
    // General bipolar-pair law:
    // https://www.ti.com/lit/ds/symlink/lm13700.pdf#page=9 (not a BA662 tempco).
    // Reference-condition predicted
    // HD3 = u^2/12: -48.3 dBc at the trim level, -36.3 dBc at twice it and
    // about -30 dBc with -0.9 dB of compression on a full saw+pulse+sub
    // open-filter voice (6.8 V peak in the voiced mixer coordinate, OQ-15).
    // With the filter open its own stage tanh is nearly linear, so on bright
    // patches this pair is the dominant odd-order nonlinearity; on resonant
    // material the cascade's 6.37 V stages lead.
    struct VoiceVcaSignalLaw
    {
        static constexpr float controlFullScaleVolts =
            CircuitDerivedResonanceProfile::controlFullScaleVolts;
        // VR34's +0.25...+0.27 V at TP7 (p. 18 s. 3).
        static constexpr float holdStandoffVolts = 0.26f;
        // R106 10k + R105 22k (p. 13).
        static constexpr float controlSeriesOhms = 32000.0f;
        // Tr20's nominal emitter-junction drop at about 0.3 mA.
        static constexpr float controlJunctionVolts = 0.62f;
        // Measured on an original 80017A by Sound Doctorin (link above),
        // corroborated by R42 on the JUNO-6/60 CPU BOARD p. 9 and Open80017a.
        static constexpr float loadOhms = 47000.0f;
        // 6 Vp-p at TP8 (p. 19 s. 6) and 4.8 Vp-p at TP19 (p. 19 s. 5).
        static constexpr float trimOutputPeakVolts = 3.0f;
        static constexpr float trimFilterPeakVolts = 2.4f;
        // 302.1 uA at bank 3's stored maximum SUSTAIN (ENV, not GATE).
        static constexpr float fullControlTailAmps =
            (controlFullScaleVolts + holdStandoffVolts - controlJunctionVolts)
            / controlSeriesOhms;
        // atanh(trimOutputPeakVolts / loadOhms / fullControlTailAmps)
        // = atanh(63.83 uA / 302.1 uA) = atanh(0.21130). atanh is not
        // constexpr, so the value is stored here and pinned by the circuit
        // suite to 1e-6.
        static constexpr float trimDrive = 0.21453375f;
        // 11.19 V at the vcaInput node.
        static constexpr float headroomVolts = trimFilterPeakVolts / trimDrive;

        // headroomVolts * tanh(volts / headroomVolts), through the engine's
        // PolyZoned kernel: |x*Q(x^2) - tanh(x)| <= 4.31e-7 over |x| < 1
        // (|volts| < 11.19 V, which covers every modelled source; the pinned
        // bound including float rounding is 1e-6), the zoned Hermite tables
        // beyond it.
        [[nodiscard]] static float shape(float volts) noexcept;
        // Fixed VR27 service gain in the model's voltage coordinate. Bank 3
        // holds maximum stored SUSTAIN (4064/4095), not the 4095 envelope
        // peak on which VoiceVcaControlLaw normalizes its current. Including
        // that ratio restores the TP19-to-TP8 voltage relation without
        // changing the existing pair drive or relative envelope law.
        [[nodiscard]] static float serviceGain() noexcept;
    };
    // The stored VCA LEVEL trim drives a second, shared uPC1252H2 after the
    // voice sum. Roland's module- and jack-board drawings establish the
    // complete nominal path: stored byte b becomes 12-bit code b<<5, IC28a's
    // resistor-derived hold crosses R30/R32 into the R31/R165-biased GC1 node,
    // and NEC specifies -5.9 mV/dB typical. The two helpers expose the intermediate
    // voltage and C7's derived time constant so the suite can check the
    // resistor solve independently of the final gain conversion. NEC's figure
    // is the part's 25 C value and is proportional to absolute temperature
    // (commonVcaControlVoltsPerDecibel): the one-argument gain is the 25 C
    // law, and the render reads the two-argument form at the jack board's
    // temperature (jackBoardCelsius).
    [[nodiscard]] static float commonVcaControlVolts(
        float dacFraction) noexcept;
    [[nodiscard]] static float commonVcaHoldTimeConstantSeconds() noexcept;
    [[nodiscard]] static float patchLevelGain(float dacFraction) noexcept;
    [[nodiscard]] static float patchLevelGain(
        float dacFraction, float jackBoardCelsius) noexcept;
    // Single-pole high-pass corner for a panel position, the gain the leg
    // returns the low band with, and the gain it returns the high band with.
    // The bass-boost position's shelf is derived from the jack-board branch
    // itself -- dry R25 plus the DC-coupled IC4b leg -- and lands on
    // +10.50 dB at DC falling to +1.41 dB in the high band across the
    // R22*(C9+C8) pole at 59.41 Hz; the third-party noise sweep those figures
    // were once fitted to now stands as corroboration.
    [[nodiscard]] static float highPassCornerHz(HighPassMode mode) noexcept;
    [[nodiscard]] static float highPassShelfGain(HighPassMode mode) noexcept;
    [[nodiscard]] static float highPassHighGain(HighPassMode mode) noexcept;

    // Each IC6 output is AC-coupled through C17/C20 (10 uF), then R54/R57
    // (1.5 kOhm), into one 10 kOhm track of the dual main VOLUME pot. These
    // expose the earlier unloaded/full-track reference transfer so research
    // fixtures can compare it with the in-circuit overloads below.
    [[nodiscard]] static float outputCouplingCornerHz() noexcept;
    [[nodiscard]] static float outputCouplingHighGain() noexcept;
    // Loaded transfer at a shaft position. The fixed per-wiper internal load
    // is the 41.3 kOhm selector ladder in parallel with the 101 kOhm headphone
    // input. These compatibility helpers describe High/open only; other
    // selector/load/mono transfers belong to OutputNetwork.
    [[nodiscard]] static float outputCouplingCornerHz(
        float volumePosition) noexcept;
    [[nodiscard]] static float outputCouplingHighGain(
        float volumePosition) noexcept;
    // The jack network after the selector: R64/R65 2.2 kOhm into JA2/JA1 with
    // C22/C21 1 nF from each jack node to ground, driven through the wiper's
    // own Thevenin resistance at a shaft position -- 46.15 kHz at full volume,
    // 33.32 kHz at half, with High selected and the jack open (OQ-17).
    [[nodiscard]] static float outputJackCornerHz(
        float volumePosition) noexcept;

    // The instrument has six voice cards; the engine will run more of them for
    // players who want the chords the hardware drops. Public because the host
    // layer clamps its VOICES parameter to the same bound and the editor draws
    // one lamp per available voice.
    static constexpr int hardwareVoices = 6;
    static constexpr int maxVoices = 16;

    // Requested product output trim, not an original-hardware circuit law.
    // Apply after the complete signal path so stacked voices keep their drive.
    static constexpr float unisonOutputLevel = 0.8f;
    static constexpr double unisonOutputTransitionSeconds = 0.005;

    // IC1a sums each voice through 33 kOhm against a 3.3 kOhm feedback
    // resistor before the shared HPF and VCA LEVEL circuit.
    static constexpr float voiceSummerGain = 3.3f / 33.0f;
    [[nodiscard]] static constexpr float voiceBusInput(float summedVoices) noexcept
    {
        return summedVoices * voiceSummerGain;
    }
    // The summed bus crosses C14 (10 uF bipolar) into the IC3 common node,
    // where R39 (33 kOhm) returns it to ground. IC1a's output impedance and
    // the CMOS input loading are negligible against R39 at this boundary.
    [[nodiscard]] static float voiceBusCouplingCornerHz() noexcept;
    // Flat and Boost add a selected 47 kOhm virtual-ground input in parallel
    // with R39 at the C14 pole. In either Cut mode, the series C10/C11 path is
    // open at the sub-hertz asymptote but its mux-side 1 MOhm bleed remains a
    // direct parallel load on the common node.
    [[nodiscard]] static float voiceBusCouplingCornerHz(
        HighPassMode mode) noexcept;
    // IC5/uPC1252H2 follows the switched HPF through the manufacturer's
    // application input network: C12 10 uF bipolar and R36 33 kOhm.
    [[nodiscard]] static float commonVcaInputCouplingCornerHz() noexcept;
    // Ideal IC2b current-to-voltage feedback pole, R16 33k || C5 22p.
    // This does not identify the M5218L's GBW or IC5's internal bandwidth.
    [[nodiscard]] static double commonVcaOutputPoleHz() noexcept;
    // C56/C50 10 uF NP, the per-voice coupling from the summed WAVE node into
    // the voice module's pin 1 VCF IN (module board p. 13). The capacitor is a
    // designator-level read; the resistance it works against is not, so the
    // corner itself is voiced -- see the constant's note in the .cpp.
    // This static helper reports the shipping reference; a comparison's total
    // resistance is reported by moduleInputCouplingResistanceOhms().
    [[nodiscard]] static float moduleCouplingCornerHz() noexcept;
    // C59 1 uF/50 V NP, the per-voice coupling from pin 3 VCF OUT into the
    // VR27/R108 network and pin 9 VCA IN (module board p. 13). R108 82 kOhm
    // fixes the raw reference's conservative maximum corner. The product's
    // service-derived per-card load is described beside the .cpp constants;
    // this static helper continues to report the raw 82k reference.
    [[nodiscard]] static float vcaInputCouplingCornerHz() noexcept;
    // The shared noise generator's own support circuit, module board p. 13:
    // Tr21's emitter-junction avalanche noise crosses C42 1 uF into the
    // BA662 level OTA's 4.7 kOhm input bias (high-pass), and the OTA's
    // output is loaded by C41 100 pF against R79 330 kOhm (low-pass). The
    // BA662 level control sits between the two poles, so its time-varying
    // gain must drive C41 rather than scale the already-shaped rail
    // afterwards.
    [[nodiscard]] static float noiseSourceHighPassHz() noexcept;
    [[nodiscard]] static float noiseSourceLowPassHz() noexcept;

private:
    // The JUCE-free suites use this narrow friend to drive one filter step, one
    // oscillator period and one envelope segment against independent
    // double-precision solves. It is not part of the plug-in API.
    friend struct YouKnowTestAccess;

    static constexpr double minimumHqProcessingRate = 176400.0;
    static constexpr int halfbandTaps = 95;
    static constexpr int latencyPadRingSize = 128;

    // --- Modelled hardware constants ---------------------------------------

    // One 8 MHz ceramic resonator (Roland 12389728 / KMFC1034T1, service
    // parts list p. 4) feeds every voice's note timer. Equal counts therefore
    // have equal steady frequency; staggered updates can still change phase.
    // No installed-part measurement establishes a different shipping value.
    // Keep this nominal coordinate for firmware tables and charging current;
    // configureDcoMasterClockHz supplies a separate physical timer frequency.
    static constexpr double masterClockHz = 8000000.0;
    // IC29 executes one state every 250 ns. The recovered pitch-write paths
    // below are timed in these states, independently of the selected DCO clock.
    // https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=8
    static constexpr double voiceCpuStateHz = 4000000.0;
    // These are recovered no-interrupt instruction-start anchors, not pin
    // edges. T is product policy at the start of ANI PA,$EF: reset control
    // starts at T-389, running LSB at T-334, and both paths' MSB at T-323 CPU
    // states. NEC does not publish exact clock-to-/WR edges, the PA4 write
    // point inside ANI, or loaded HD14051BP/0.01-uF settling. The ADC interrupt
    // is re-masked before this window. A serial handler can abandon only the
    // running path's 13 states before DI; the reset path enters DI four states
    // before its control store. Once either DI begins, the complete protected
    // PIT transaction finishes before a voice handler restarts the main loop.
    // Unresolved serial wire and NMOS entry timing stay unmodelled.
    static constexpr double dcoPitchPrestageStates = 389.0;
    static constexpr double pitResetDiToControlStates = 4.0;
    static constexpr double pitControlToLsbStates = 55.0;
    static constexpr double pitDiToLsbStates = 42.0;
    static constexpr double pitLsbToMsbStates = 11.0;
    static constexpr std::uint32_t minimumDivider = 8u;
    static constexpr std::uint32_t maximumDivider = 65535u;
    // The whole instrument is served by one converter and three 8-way muxes:
    // 18 per-card holds (DCO, VCF and ENV/GATE VCA for six cards), five shared
    // holds (sub, stored VCA LEVEL, PWM, resonance and noise), and one unused
    // mux channel. The scan repeats every 4.2 ms.
    static constexpr double controlScanHz = 1000.0 / 4.2;
    // Rate at which the modelled component wander advances. Fixed in seconds,
    // not in samples, so it does not change with the quality setting.
    static constexpr double driftUpdateHz = 375.0;

    // Ramp generator. The compensation voltage drives a resistor into the
    // integrator's virtual ground, so capacitor current is constant and the
    // rising ramp is straight. The discharge transistor gives only the reset
    // its finite slope.
    //
    // Sibling corroboration of the linear form (JUNO-6 Service Notes, CPU
    // board p. 9, May 10 1982, read 2026-09-17): the discrete DCO integrates
    // C7 0.001G on a 1/2 TL082 (IC16) and resets it through TR5 with R35
    // 2.2 ohm in series, driven by the 8253 edge through C6 270 pF against
    // R34 10 kohm. With 2.2 ohm the RC is 2 ns; what bounds the flyback is
    // the amplifier, whose output has to traverse the 12 Vpp ramp while the
    // transistor holds the capacitor: at the TL082's typical 13 V/us that is
    // about 0.9 us of straight, slew-limited fall (1 nF * 13 V/us = 13 mA,
    // inside its output drive). So the reset of the sibling circuit is
    // linear, not exponential, and lasts under a microsecond. The MC5534A's
    // internal amplifier slew is unpublished, so the 2.2 us here stays a
    // compatibility value of the same form; the two differ by under
    // 0.004 dB at 20 kHz (sinc nulls at 455 kHz against 1.1 MHz).
    // https://www.synfo.nl/servicemanuals/Roland/JUNO-6_SERVICE_NOTES.pdf#page=9
    static constexpr double rampResetSeconds = 2.2e-6;
    static constexpr float rampAmplitudeVolts = 12.0f;
    // The sub's mixer coordinate, here rather than beside its two siblings in
    // the .cpp because the DCO-scan audit's analytic Fourier reference states
    // the divider's own +/-V levels independently of the engine and must move
    // with it. It used to restate the number as a literal, which made this
    // constant silently unpinnable; the audit now reads it.
    //
    // Re-voiced 5.0 -> 7.57 on 2026-09-04, on the owner's decision, against
    // independent sibling/reference models. Frequency-matched at 261.63 Hz, so
    // any response difference cancels exactly, sub against saw reads +8.49 dB
    // on Ultramaster KR-106 and +6.87 dB on an independent sibling-era
    // measurement against this model's former +4.89; on the same measurement
    // pulse against saw reads within 0.3 dB across references, so it is the
    // sub leg alone that sat low. 7.57 follows KR-106, the one of the two that
    // models the 106 rather than the JUNO-6.
    //
    // It remains VOICED and is not promoted by this. Two models cannot close
    // an open question, they disagree by 1.6 dB about the size of the
    // correction, and KR-106's own pulse reading is an outlier against both
    // other models, so its internal balance is not a reference either. What
    // changed is that the former value was the outlier on the one source
    // coordinate this project has never had an end-to-end anchor for. OQ-15's
    // take 03, recorded from an identified unit, is still what settles it.
    static constexpr float subMixVolts = 7.57f;
    // C54 ".001G" on module board p. 13: the G tolerance code is +/-2 %,
    // and no per-card trimmer touches the ramp. See rampCurrentScaleFor.
    static constexpr float rampCapacitorToleranceClass = 0.02f;
    // ADJUSTMENT s. 10 (p. 19): VR31 -- one shared PWM trimmer -- is set for
    // exactly 50 % on CH1 with PWM at 5, and the other channels are then
    // accepted if they read 48-52 %. That is a joint window on each card's
    // NET duty at the trim point, ramp error and comparator error together,
    // relative to a trimmed CH1. The dispersion draws that net residual.
    static constexpr float pwmDutyAcceptanceHalfWidth = 0.02f;
    // At B-2 coordinate 0x5400 the pair is code 0x0100 and count 0x1dfb.
    // Their product is a gain-free centre anchor for the approximately 12 Vpp
    // ramp: other pairs retain the B-2 law's small settled amplitude ripple,
    // and its saturated upper codes can no longer be normalized back to unity.
    static constexpr float dcoRampReferenceProduct =
        0x0100u * 0x1dfbu;
    // Compatibility ceiling for delayed hybrid cycles: the schematic powers
    // the ramp MC5534A from +/-15 V but does not specify its installed output
    // swing. +15 V is therefore an ideal supply bound, not a measured clamp.
    static constexpr float dcoPositiveRailVolts = 15.0f;

    // Four-pole transconductor cascade. The 560/68560 divider below is inside
    // the part, so each differential pair sees an attenuated copy of the stage
    // difference and the small-signal pole in module-node coordinates is
    //
    //     wc = Ig * stageAttenuation / (2 Vt C)  with C = 240 pF,
    //
    // equivalently wc = Ig / (C H) with H = 2 Vt / stageAttenuation = 6.37 V,
    // the pair's linear span referred to the node and the coordinate the
    // solver actually runs in. Dropping the divider here states a pole 122x
    // too high -- it would put the 700 uA saturation at 8.9 MHz instead of the
    // 72.9 kHz that divider actually leaves. (The shipped
    // vcfControlSaturationHz is 64 kHz, which is *not* that figure; see its
    // own comment for why the constant nonetheless stands.) The suites solve
    // the same ODE.
    static constexpr float thermalVoltage = 0.026f;
    [[nodiscard]] static const VcaControlCircuit& voiceVcaControlCircuit(bool evidence = false) noexcept;
    [[nodiscard]] static const EvidenceVcaCalibration& evidenceVcaCalibration() noexcept;
    [[nodiscard]] static const VcaJunctionTemperatureCircuit& voiceVcaJunctionCircuit() noexcept;
    [[nodiscard]] static bool voiceVcaJunctionTemperatureEnabled(
        const EngineParameters& parameters) noexcept
    {
        return parameters.enableEvidenceVcaCalibration
            && parameters.enableVoiceVcaJunctionTemperature;
    }
    // Roland's JUNO-6/JUNO-60 CPU BOARD p. 9 prints the four IR3109 stage
    // capacitors as "240PJ" -- C1, C2, C3, C4 alongside the seven 68K -- so
    // both the value and its tolerance class come from the drawing rather than
    // from an analyst's summary of it. The competing 270 pF in circulation is
    // the Analogue Renaissance clone's own value, re-proportioned around
    // different actives, and a de-potted original reads ~250 pF on a hand
    // meter, which is 240 within tolerance. Anchored.
    static constexpr float poleCapacitorFarads = 240.0e-12f;
    // Each stage attenuates its differential input by 560 / (68000 + 560)
    // before the transconductor's differential pair sees it. That attenuator
    // refers the pair's linear span to about +/-6.4 V in the filter-module
    // input coordinate; the upstream WAVE-to-input level remains OQ-15.
    static constexpr float stageAttenuation = 560.0f / (68000.0f + 560.0f);
    static constexpr float otaHeadroomVolts = 2.0f * thermalVoltage / stageAttenuation;
    // The resonance return's linear span at the node for a card solved with
    // `stageHeadroom`: the same 2 Vt through the return's 100k/1.5k divider
    // rather than the stages' 560/68560 one. One module, one temperature, so
    // it is the stage headroom times a ratio of resistors; written as a
    // ratio to the nominal so a 25 C card reproduces loopHeadroomVolts bit
    // for bit. See EngineParameters::enableResonanceHeadroomTemperature.
    [[nodiscard]] static constexpr double resonanceHeadroomFor(
        double stageHeadroom) noexcept
    {
        return static_cast<double>(
                   VoicedResonanceCompatibilityProfile::loopHeadroomVolts)
             * (stageHeadroom / static_cast<double>(otaHeadroomVolts));
    }
    // Half-span of the integrating capacitors' tolerance. The four parts are
    // discrete, so nothing trims them into agreement.
    //
    // The BOUND is no longer unsourced: the drawing's "240PJ" carries the J
    // tolerance code, which is +/-5 %, so Roland specifies the band these
    // parts are bought to. What the drawing cannot say is how a real
    // population fills it -- a purchase tolerance is a guaranteed maximum, not
    // a standard deviation, and parts habitually cluster well inside it. So
    // this stays voiced, but voiced INSIDE an anchored bound of 0.05 rather
    // than against nothing at all, and it stays at the end that claims least.
    // OQ-10's population data still owns the point value.
    static constexpr float vcfStageCapacitorToleranceBound = 0.05f;
    static constexpr float vcfStageCapacitorTolerance = 0.02f;
    static_assert(vcfStageCapacitorTolerance <= vcfStageCapacitorToleranceBound,
                  "the seeded capacitor spread must stay inside the J class "
                  "tolerance Roland prints on the part");
    // The two VCF trims are the exception among the card dispersions: Roland
    // prints their acceptance. ADJUSTMENT procedures 7/8 (p. 19) repeat the
    // FREQ trim (248 Hz with C4 held, converter code 6272) and the WIDTH
    // trim (992 Hz with C6 held, two octaves up) "until satisfactory result
    // is obtained (within +/-10 cents on the tuner)" -- the procedure bounds
    // the two CHECK POINTS, not an offset and a slope separately, and the
    // note that the procedures interact means both windows hold jointly on a
    // passing card. The conservative prior draws each check point's residual
    // independently inside +/-2.5 cents and takes the line through them:
    // `cutoffOffsetError` is the C4-point draw, `cutoffScaleError` the
    // C6-point draw, interpolated in counts about the anchored code-6272
    // trim point (extrapolation beyond the checked span is unbounded, as the
    // procedure leaves it). Anchored acceptance windows (2026-08-20 pass),
    // replacing the former voiced +/-0.07 octave and +/-5% magnitudes that
    // no source bounded. Field drift beyond the windows belongs to `aging`.
    static constexpr float vcfTrimAcceptanceCents =
        VoiceResidualEstimates::vcfServiceAcceptanceCents;
    static constexpr float vcfTrimResidualOctaves =
        VoiceResidualEstimates::vcfServiceResidualCents / 1200.0f;
    static constexpr float vcfFreqTrimAnchorCounts = 6272.0f;
    static constexpr float vcfWidthTrimSpanCounts = 2.0f * vcfCountsPerOctave;
    // The aged-unit lead's two magnitudes (see EngineParameters::aging):
    // about a quarter tone of flatward VCF drift at full weight, and the
    // +3.52 dB noise-trim drift the same account measured against the
    // 4 Vp-p spec. Voiced, single-unit lineage.
    static constexpr float agingCutoffDriftCents = -50.0f;
    static constexpr float agingNoiseDriftDecibels = 3.52f;
    // Early-effect transconductance modulation inside the cascade. With
    // V_A ~ 100 V and a few hundred millivolts of collector swing at the
    // differential pair, the fractional change in g is a few parts per
    // thousand -- the 0.005 the modelling notes state. A revision used 0.08
    // here, sixteen times that, which is a signal-dependent cutoff shift large
    // enough to hear as odd-harmonic grit on every resonant sweep.
    static constexpr float otaEarlyEffectCoefficient = 0.005f;
    // Conservative residual estimated from the AS3109's typical
    // 0.33%/degC "Tempco of frequency control" row. That replacement-IC row
    // has no min/max and concerns the control coefficient: it does not bound
    // an original 80017A's residual cutoff drift at a fixed installed CV.
    // https://www.alfatriode.lv/eng/sc/AS3109.pdf (v2, 2022-04-29)
    //
    // The module board also carries R111, a 560 Ohm positor --
    // a PTC thermistor, listed as such in the parts legend -- returning the CV
    // divider node to ground for compensation. Retaining 10% of the proxy
    // coefficient assumes 90% compensation; that is an engineering estimate,
    // not an upper bound or a measured residual. Installed compensated
    // behavior and its statistics remain unknown.
    static constexpr float vcfCutoffTempcoPerCelsius =
        VoiceResidualEstimates::vcfResidualTempcoPerCelsius;
    // Card-to-card thermal gradient across the chassis, in degrees Celsius at
    // the card nearest the supply, falling exponentially with the card index.
    // Shared by the headroom and cutoff paths so the two cannot disagree.
    static constexpr float chassisGradientPeakCelsius = 4.0f;
    static constexpr float chassisGradientCards = 2.5f;
    [[nodiscard]] static float chassisGradientCelsius(int cardIndex) noexcept;
    // The same profile averaged over the six physical cards. This centres
    // the raw thermal model; each card's fixed service trim subsequently
    // absorbs its own temperature offset at the declared reference time.
    [[nodiscard]] static float chassisGradientMeanCelsius() noexcept;
    // The gradient's per-card cutoff factor at a point on the warm-up law.
    // The gradient is the supply's heat reaching the cards unequally: absent
    // at power-on, when everything is at ambient, and growing on the same
    // clock as the chassis rise, since no separate time constant for the
    // conduction across the cage is measured.
    [[nodiscard]] static double thermalFilterOmegaScaleFor(
        const EngineParameters& parameters, int cardIndex,
        float warmupFraction) noexcept;
    [[nodiscard]] static float boundedThermalFilterOmegaStep(
        float baseOmegaStep, const EngineParameters& parameters,
        int cardIndex, float warmupFraction) noexcept;
    // Roland publishes an approximate 5 Hz--50 kHz range, but no qualifying
    // capture fixes the high-code saturation shape. Keep the established
    // exponential law and apply an explicit product safety cap at that stated
    // endpoint rather than inventing a knee and asymptote.
    static constexpr float vcfSafetyCapHz = 50000.0f;

    // Hold-capacitor slew after the converter. VCF and voice-VCA use the
    // 522us VCF value and retained 687us linear VCA reference. The default VCA
    // instead couples C58 to Tr20's current-dependent incremental resistance
    // (YouKnowVcaControl.h); the common VCA derives its separate value
    // from C7 and its loaded jack-board resistor network. PWM and SUB derive
    // theirs from p. 13's designator-complete post-hold smoothing networks
    // (OQ-07): the PWM hold reaches the comparators through IC17a's parallel
    // R118+VR31/C62 feedback and the R119/C63 output pole (YouKnowPwmControl),
    // and the stored SUB level reaches its mixer OTA through R11 into C1
    // ahead of the R9/R10 inverter.
    // Both networks settle to their held value, so the calibrated DC laws are
    // untouched; what they add is the lag the hardware's PWM LFO and level
    // staircase actually cross. IC26's RESO channel instead shares IC24's
    // direct-follower topology below and steps at the write; see the note
    // beside the retired constant further down.
    //
    // The DCO pitch-CV and NOISE holds have no post-hold network at all on
    // p. 13: six of IC24's seven '.01x7' holds (C79, C78, C74, C77, C73, C76)
    // feed the unity followers IC20a/b, IC16a/b, IC19a/b ('072 or 082 x3')
    // straight onto the DCO CV bus for CH1-CH6 -- the seventh, C75, is the SUB
    // hold through IC17b into R11/C1 and keeps its declared network above --
    // and IC26's C85 ('.01x8', C80-C87) feeds IC22d straight into VR32/R115.
    // Their finite acquisition includes the installed HD14051BP, the 10 nF
    // hold and its TL082 source. Hitachi's 15 V table gives 80 ohm typical /
    // 280 ohm maximum at 25 C (300 ohm at 85 C). Those are test coordinates,
    // not installed-condition bounds: p. 13 gives IC24/23 +5 V at pin 16,
    // ground at pin 8, and a shared negative pin-7 rail from Tr23. Its
    // R121 39k / R122 10k base divider is about -11.94 V unloaded, with the
    // PNP emitter above that by VBE. IC26 instead has +15 V at pin 16 and
    // a pin-7 R132 10k / R128 1k divider near -1.36 V. Thus neither the
    // +5 V logic supply nor an exact 15 V analog span is the whole circuit.
    // At the 15 V table's two resistances, an IDEAL RC has tau = 0.8/2.8 us,
    // but a full-scale 12-bit step takes ln(8192)*tau = 7.21/25.23 us to
    // reach half an LSB. Tau is not settling time. The 25 mA signal-current
    // row is an absolute maximum, not a guaranteed charging current, and
    // the small-load switching/slew tables do not qualify 10 nF acquisition.
    // Nor does every hold stay enabled for >=97 us: B-2's NOISE write at
    // 07b2 reaches the next RES inhibit at 082f after 141/159 states
    // (35.25/39.75 us, sustain off/on, no interrupts). These are instruction
    // starts; the PA latch edge inside ANI/ORI is unpublished. The same
    // 082f routine inhibits every mux before updating PB and PC, so their
    // staggered bytes do not justify injecting a glitch into a held CV.
    // Tools/AuditControlDacTiming.py checks the pinned listing and derives
    // these conditional estimates independently of the audio engine.
    // Direct assignment remains an ideal-acquisition approximation, not a
    // demonstrated two-sample settling bound. The retired 522 us DCO/NOISE
    // slews have no post-hold capacitor/resistor network to justify them.
    // Charge injection remains unmeasured and unmodelled. Droop ships at
    // the sheets' typicals (EngineParameters::enableConverterHoldDroop):
    // the table's 10 pA off-channel leakage plus TI's 25 C typical follower
    // bias -- 65 pA TL08xC behind IC24's DCO and SUB holds, 30 pA TL064C
    // behind IC23's and IC26's (IC15/18 and IC21/22 are '064x2') -- gives
    // 31.5/16.8 uV over 4.2 ms on 10 nF, against a 2.45 mV LSB, with the
    // follower's share doubling every 10 C. Those are typicals and a
    // convention for the sign, not installed limits or a measured drift
    // direction; 1 uA maximum leakage is not a nominal noise or droop
    // source. References and supply-node derivation:
    // https://www.kiwitechnics.com/downloads/Kiwi-106/Roland%20Juno-106%20Service%20Manual.pdf#page=13
    // https://akizukidenshi.com/goodsaffix/hd14051b_e.pdf#page=2
    // https://www.ti.com/lit/ds/symlink/tl082.pdf (TL08xC bias table)
    // https://www.ti.com/lit/ds/symlink/tl064.pdf (TL064C bias table)
    static constexpr float vcfHoldSlewSeconds = 522.0e-6f;
    static constexpr float voiceVcaHoldSlewSeconds = 687.0e-6f; // linear A/B reference
    static constexpr float pwmHoldFirstPoleSeconds =        // ~3.249 ms
        static_cast<float>(PwmControlCircuit::feedbackPoleSeconds);
    static constexpr float pwmHoldSecondPoleSeconds =       // 0.2209 ms
        static_cast<float>(PwmControlCircuit::outputPoleSeconds);
    static constexpr float subSmoothingR11Ohms = 1.0e3f;
    static constexpr float subSmoothingC1Farads = 10.0e-6f;
    static constexpr float subHoldSlewSeconds =              // 10 ms
        subSmoothingR11Ohms * subSmoothingC1Farads;
    // p. 13 '.01x7' (IC24, C73-C79) and '.01x8' (IC26, C80-C87).
    static constexpr float converterHoldFarads = 10.0e-9f;
    // Hitachi HD14051B, 15 V table coordinate, 25 C maximum; this diagnostic
    // checks one ideal-RC time constant, not installed acquisition/settling.
    // https://akizukidenshi.com/goodsaffix/hd14051b_e.pdf#page=2
    static constexpr float hd14051MaximumOnResistanceOhms = 280.0f;
    static_assert(hd14051MaximumOnResistanceOhms * converterHoldFarads
                      < 1.0f / 192000.0f,
                  "the conditional 15 V reference RC time constant exceeds "
                  "one sample at the 192 kHz reference");
    // What ramps a hold between its writes (see
    // EngineParameters::enableConverterHoldDroop): Hitachi's 25 C typical
    // off-channel leakage for the HD14051B, and TI's 25 C typical input bias
    // for the two follower families p. 13 names. TI states an FET input's
    // bias current "approximately doubles for every 10 C" of temperature.
    // https://akizukidenshi.com/goodsaffix/hd14051b_e.pdf#page=2
    // https://www.ti.com/lit/ds/symlink/tl082.pdf (TL08xC, 65 pA typ)
    // https://www.ti.com/lit/ds/symlink/tl064.pdf (TL064C, 30 pA typ)
    static constexpr float hd14051OffLeakageAmps = 10.0e-12f;
    static constexpr float tl08xInputBiasAmps = 65.0e-12f; // IC24's followers: DCO, SUB
    static constexpr float tl064InputBiasAmps = 30.0e-12f; // IC23's and IC26's followers
    static constexpr float fetBiasDoublingCelsius = 10.0f;
    // One R-2R DAC serves every hold. IC28a (R131 10k over R130 4.99k, the
    // network commonVcaBufferGain derives) buffers it for IC24 and IC23, so
    // their holds see 5 V * 10k/4.99k across 4096 codes; IC27b buffers it
    // for IC26 at ControlDac::positiveBranchSpanVolts. Both are about
    // 2.45 mV per code.
    static constexpr float invertingBranchLsbVolts =
        5.0f / 4096.0f * (10000.0f / 4990.0f);
    // The rate a hold's voltage falls at the modelled board temperature:
    // (mux leakage + follower bias * 2^((T - 25 C) / 10 C)) / 10 nF.
    [[nodiscard]] static float converterHoldDroopVoltsPerSecond(
        float followerBiasAmps, float boardCelsius) noexcept;
    // The RESO CV destination has no post-hold network at all, so it is not on
    // the list above. IC26's C86 ('.01x8') feeds IC22c, whose output runs as
    // bare wire into the card, through VR26 20KB and R107 27k to the
    // grounded-base Tr18 -- p. 13 draws no capacitor anywhere on that run, and
    // CH2's VR21/R88/Tr15 is identical. That is the same direct-follower
    // topology as the DCO and NOISE holds, whose own 522 us compatibility
    // slews the same bound retired, so resonance steps at the write too. The
    // 522 us it used to carry was the first commit's single undifferentiated
    // control slew and never had a network behind it.
    // The shared white-noise generator and each card's microscopic filter
    // excitation represent continuous-time noise densities.  Their discrete
    // sample amplitudes therefore grow with sqrt(processing rate).  The
    // existing 48 kHz HQ render runs at 192 kHz internally, so that rate is
    // the compatibility reference whose sound and factory balance stay put.
    static constexpr double noiseReferenceRateHz = 192000.0;
    // How fast a card's current draw, and therefore the regulator loading it
    // causes, follows the audio it is passing. This used to be a fixed
    // per-internal-sample coefficient, which made the same patch droop four
    // times faster with HQ on than with it off -- a quality setting is not
    // allowed to change what the supply does. Expressed against the same
    // 192 kHz compatibility reference as the noise densities, so the existing
    // 48 kHz HQ render keeps the behaviour it had. A voice whose amplifier is
    // shut (a key held at sustain 0) feeds the follower an exact zero, and
    // the decay would park in subnormals about 0.5 s later; without
    // flush-to-zero, which the Rack sets nowhere, every later update costs
    // tens of times more. So every update of voice.energy passes through
    // FlushDenormal; its 1e-20 floor is hundreds of dB below any level
    // the follower tracks, so ordinary playing does not move.
    static constexpr float voiceEnergyFollowerSeconds =
        static_cast<float>(1000.0 / noiseReferenceRateHz);
    // Cutoff counts the reference moves per volt of rail deviation. Named so
    // the droop has one transfer rather than an unlabelled number at the
    // summing point. Voiced, like the droop coefficient it multiplies.
    static constexpr float railToCutoffCountsPerVolt = 35.0f;
    // Rectifier ripple on the card rail (see EngineParameters::enableRailRipple).
    // Power supply board p. 16: the +/-15 V reservoirs are 3300 uF/35 V
    // behind the RED-BLK secondary rated 19 Vrms at 0.25 A, and IC2 is an
    // M5230L dual tracking regulator; its sheet (Mitsubishi General Purpose
    // ICs databook, 1987, p. 4-8) specifies ripple rejection 68 dB typical
    // at 120 Hz. The identified reference unit's background capture carries
    // 120 Hz rail hum, so it runs on 60 Hz mains; the transformer's primary
    // takes 100, 117, 220 or 240 V at either mains frequency.
    static constexpr float railReservoirFarads = 3300.0e-6f;
    static constexpr float railSecondaryRatedAmps = 0.25f;
    static constexpr float railRegulatorRippleRejectionDb = 68.0f;
    static constexpr float mainsFrequencyHz = 60.0f;
    // A full-wave reservoir drawn at a constant current I sags I / (2 f C)
    // between charging peaks, a sawtooth whose fundamental at 2 f has
    // amplitude (that swing) / pi; the regulator passes that fundamental
    // 68 dB down. The sawtooth's harmonics have no published rejection and
    // are not carried.
    [[nodiscard]] static float railRipplePeakVolts() noexcept;
    enum class EnvelopeStage { Idle, Attack, Decay, Sustain, Release };

    // Hash-matched B-2 firmware mechanics: a 14-bit integer advanced once per
    // scan. Compact arithmetic generators reproduce the coefficient tables'
    // observable laws without storing either the ROM or complete table dumps.
    // The attack is a straight line -- a fixed increment added per pass. The
    // falling segments are *multiplicative*: the distance to the target is
    // scaled by a per-pass coefficient, so decay and release curve
    // exponentially in the control-voltage domain and a falling segment ends
    // when integer truncation reaches the target exactly. A key that comes
    // back mid-release attacks from the level it is at, because the firmware
    // never resets the accumulator, and raising the sustain slider mid-note
    // snaps the level up in one pass while lowering it decays down at the
    // decay rate -- both of which the straight-line model this replaced got
    // wrong.
    struct Envelope
    {
        EnvelopeStage stage { EnvelopeStage::Idle };
        std::uint16_t level { 0u };
        float value { 0.0f };

        // B-2 keeps these latches separately (FF07/FF08/FF33). In
        // particular, attack overflow sets the latter two without clearing
        // FF07; a key-up before the next calculation still takes one decay.
        bool attackPhase { false };
        bool decayPhase { false };
        bool phase { false };
        bool gate { false };       // FF10, changed by voice commands
        bool running { false };    // FF11, sampled at the start of a pass

        void reset() noexcept;
        void noteOn() noexcept;
        void noteOff(bool hold = false) noexcept;
        void latchGate(bool hold) noexcept;
        float tick(std::uint16_t attackIncrement,
                   std::uint16_t decayMultiplier,
                   std::uint16_t sustain,
                   std::uint16_t releaseMultiplier) noexcept;
    };

    // Bandlimiting support. Every discontinuity the oscillator produces is
    // repaired from a continuous step response built by numerically integrating
    // a windowed sinc, rather than from a closed-form polynomial fit. The ideal
    // discontinuity is subtracted only after interpolation so lookup never
    // crosses the residual's unit jump at t=0. Integrating once more and
    // subtracting the ideal ramp yields the continuous slope residual used for
    // slope discontinuities.
    static constexpr int correctionHalfWidth = 24;
    static constexpr int correctionRing = 2 * correctionHalfWidth;
    static constexpr int correctionOversample = 64;
    static constexpr int correctionTableLength =
        correctionRing * correctionOversample + 1;

    // One waveform's correction accumulator. The naive signal is delayed by the
    // table's half width so a discontinuity can be repaired symmetrically,
    // which a causal-only correction cannot do.
    struct BandlimitedTrack
    {
        std::array<float, correctionRing> ring {};
        std::array<float, correctionHalfWidth> delay {};
        int base { 0 };
        bool primed { false };

        void reset() noexcept;
        void prime(float value) noexcept;
        [[nodiscard]] float advance(float naive) noexcept;
    };

    // Immutable reconstruction primitives are shared by all plug-in instances.
    // H=24 at 64x is about 24 KiB, and rebuilding/copying those same values into
    // every engine would add instance memory without adding any unit character.
    struct CorrectionTables
    {
        std::array<float, correctionTableLength> stepResponse {};
        std::array<float, correctionTableLength> slopeResidual {};
    };

    // Programmable divider, analogue ramp integrator, pulse comparator and
    // divide-by-two sub: one complete oscillator cell.
    struct Dco
    {
        enum class PitState : std::uint8_t
        {
            stopped,
            awaitingCount,
            awaitingInitialLoad,
            running
        };

        // Rising/falling name the M82C53 OUT transition produced on a TP5
        // falling/count edge; they are not names for TP5 itself.
        enum class PitEvent : std::uint8_t
        {
            initialLoad,
            fallingEdge,
            risingEdge
        };

        enum class PitWriteState : std::uint8_t
        {
            idle,
            awaitingPitchPrestage,
            awaitingLsb,
            awaitingMsb
        };

        // `divider` is the count currently in the counter element. A complete
        // count-only LSB/MSB write updates only the count register; Mode 3
        // transfers it to the counter element after the current OUT half-cycle.
        std::uint32_t divider { 4545u };
        std::uint32_t pendingDivider { 4545u };
        bool pendingDividerValid { false };
        PitState pitState { PitState::stopped };
        bool pitOutHigh { true };
        // One voice CPU can have only its current fixed pitch transaction in
        // flight. Its pre-stage latches pitch state, then the LSB latch becomes
        // a complete count register on the MSB; no general CPU queue is needed.
        PitWriteState pitWriteState { PitWriteState::idle };
        std::uint32_t pitWriteDivider { 4545u };
        double cpuStatesToWrite { 0.0 };
        // Engine construction has no earlier powered-card capacitor state.
        // Keep that initialization policy explicit; a warm ramp held at its
        // positive supply bound also has zero slope/reset time and must not be
        // mistaken for cold.
        bool coldInitialLoadPending { false };
        // Remaining selected input-clock periods to the next CE load or OUT
        // transition. While CE awaits both count bytes this is instead only
        // the continuously running selected-CLK phase. A pending shared range
        // handoff may make the retained old-cycle remainder longer than one
        // newly selected period.
        double pitClocksToEvent { 0.0 };
        // Nominal count/clock period in processing samples. Actual timer
        // period is this divided by dcoMasterClockRatio_. Neither coordinate
        // controls charging current at fixed held CV and RANGE.
        double periodSamples { 100.0 };
        // Linear C54 compatibility model. Positive OUT starts the discharge;
        // its exact transistor waveform remains unmeasured, so the established
        // finite linear reset is retained without claiming it is that waveform.
        double rampValue { -1.0 };
        double rampSlopePerSecond { 0.0 };
        double resetSecondsRemaining { 0.0 };
        // Optional physical reset retains capacitor voltage at gate opening.
        // Target is expressed in this cell's fixed base-voltage coordinate.
        bool physicalResetActive { false };
        double resetTargetValue { -1.0 };
        double resetTimeConstant { 1.0 };
        // Double accumulation prevents cancellation between the sharp reset
        // onset and its distributed exponential curvature at short Rd*C.
        // The shipping compatibility path continues to use saw.ring alone.
        std::array<double, correctionRing> resetSawCorrection {};
        // A supply-limited charge is distinct from every other zero-slope
        // state. While held, live card-current changes reproject rampValue so
        // the physical capacitor node remains exactly +15 V.
        bool positiveRailHeld { false };
        // Fixed coordinate scale for the retained capacitor voltage. It is
        // selected at the zero-charge boundary only; a held-CV update changes
        // the derivative immediately without reinterpreting existing charge.
        float renderScale { 1.0f };
        float pulseState { -1.0f };
        // The divider's output level is the whole of its state. Holding a
        // separate toggle alongside it only creates a way for the two to
        // disagree, which is what made the first half-cycle after a retrigger
        // twice as long as every other one.
        float subState { 1.0f };
        // Tr19's collector releases after the divider changes state. Retain
        // the remaining physical storage time across sample/grid boundaries;
        // moving only the BLEP timestamp would clip late-in-sample delays.
        double subStorageSecondsRemaining { 0.0 };
        [[nodiscard]] float subOutputState() const noexcept
        {
            return subStorageSecondsRemaining > 0.0 ? -1.0f : subState;
        }
        BandlimitedTrack saw {};
        BandlimitedTrack pulse {};
        BandlimitedTrack sub {};

        [[nodiscard]] static std::uint32_t mode3HalfClocks(
            std::uint32_t count, bool outHigh) noexcept;
        // A control word stops CE while the selected PIT input-clock phase
        // continues. The later complete LSB/MSB pair arms the next-clock load.
        [[nodiscard]] bool programMode3(
            double clocksToNextInputEdge) noexcept;
        void stageMode3Count(std::uint32_t count) noexcept;
        [[nodiscard]] PitEvent consumePitEvent() noexcept;
        void reset() noexcept;
    };

    // Four transconductor stages plus the inverting resonance return. The
    // physical continuous-time equations are advanced directly with two
    // half-interval, five-stage Merson steps. A causal current-plus-three-past
    // reconstruction supplies the input at every stage abscissa without
    // lookahead.
    struct OtaCascade
    {
        static constexpr std::array<double, 7> controlNodePositions {
            0.0, 1.0 / 6.0, 1.0 / 4.0, 1.0 / 2.0,
            2.0 / 3.0, 3.0 / 4.0, 1.0
        };
        struct ControlTrajectory
        {
            std::array<double, controlNodePositions.size()> omegaStep {};
            std::array<double, controlNodePositions.size()> feedback {};
            std::array<double, controlNodePositions.size()> headroom {};
            bool uniformOmega { false };
            bool uniformFeedback { false };
            bool uniformHeadroom { false };
        };

        // Capacitor voltages are the complete physical state. Double precision
        // keeps the explicit high-order step from throwing away the accuracy
        // it gains over the former float path-average solve.
        std::array<double, 4> state {};
        std::array<float, 4> offsetVoltage {};
        // The resonance BA662's input offset in module-node volts. Its pair
        // sees stage four through the 100k/1.5k divider, so a pair offset
        // stands `loopDividerRatio` times taller at the node. It is added to
        // the pair's differential input inside the loop return, so the
        // gm*V_os feedthrough scales with the control current and is exactly
        // zero with the loop open.
        float resonanceOffsetVolts {};
        // Independent equivalent input voltages of each stage's resistor
        // network. They use the audio input's same causal cubic reconstruction
        // at the solver nodes; none enters the resonance compensation input.
        std::array<std::array<double, 4>, controlNodePositions.size()> stageNoiseAt {};
        std::array<std::array<double, 4>, 4> stageNoiseHistory {};
        int stageNoiseHistoryCount { 0 };
        void setStageNoise(const std::array<double, 4>& volts) noexcept;
        void prepareStageNoise(unsigned int nodeMask) noexcept;
        // Sample-grid support, not circuit memory. Point zero is the most
        // recent completed endpoint; the current endpoint supplied to process
        // is the fourth point of the causal cubic interpolant.
        std::array<double, 3> inputHistory {};
        // Startup and a changed numerical grid do not yet own three uniformly
        // spaced endpoints. Ramp linear -> quadratic -> cubic instead of
        // treating reset zeros or old-grid points as measured history.
        int inputHistoryCount { 0 };
        // Each stage integrates into its own 240 pF capacitor, so each pole
        // sits where that capacitor's tolerance puts it. Unity is the
        // calibrated nominal model, where all four coincide.
        std::array<float, 4> gScale { 1.0f, 1.0f, 1.0f, 1.0f };
        // Cutoff, resonance and thermal headroom are physical controls which
        // can slew between internal endpoints. Interpolating their two known
        // endpoints at the RK nodes avoids turning the present endpoint into
        // a zero-order hold. The first call is primed at its current values.
        double previousOmegaStep { 0.0 };
        double previousFeedback { 0.0 };
        double previousHeadroom { 0.0 };
        bool parameterHistoryPrimed { false };

        static constexpr int integrationSubsteps = 2;
        static constexpr int rhsEvaluationsPerInterval = 10;

        // The concrete tableaux `VcfSolverMode` resolves to. A mode names the
        // *cheapest* tableau it is willing to use; `planTableau` below escalates
        // it on the intervals where that tableau is not numerically
        // admissible, so a rung is a cost ceiling rather than a promise about
        // a particular interval. Merson is the bottom of that escalation for
        // every rung, not a peer of the other two.
        //
        // Every abscissa is a `controlNodePositions` entry, which is what lets
        // the whole ladder share one reconstruction grid and one hold
        // trajectory:
        //
        //   MersonHalf  0, 1/6, 1/6, 1/4, 1/2 | 1/2, 2/3, 2/3, 3/4, 1
        //   Rk4Half     0, 1/4, 1/4, 1/2      | 1/2, 3/4, 3/4, 1
        //   Rk4Full     0, 1/2, 1/2, 1
        enum class Tableau : std::uint8_t
        {
            MersonHalf, Rk4Half, Rk4Full
        };
        // Which of the seven control nodes each tableau reads, as a bit per
        // ordinal. The reconstruction loop skips the rest: a full-interval rung
        // needs three of the seven causal-cubic reconstructions, not all seven.
        [[nodiscard]] static constexpr unsigned int tableauNodeMask(
            Tableau tableau) noexcept
        {
            switch (tableau)
            {
                case Tableau::MersonHalf: return 0b1111111u;
                case Tableau::Rk4Half:    return 0b1101101u;
                case Tableau::Rk4Full:    return 0b1001001u;
            }
            return 0b1111111u;
        }
        [[nodiscard]] static constexpr int tableauRhsEvaluations(
            Tableau tableau) noexcept
        {
            switch (tableau)
            {
                case Tableau::MersonHalf: return 10;
                case Tableau::Rk4Half:    return 8;
                case Tableau::Rk4Full:    return 4;
            }
            return 10;
        }

        // Largest normalized step `|h * lambda|` over the whole interval that
        // each RK4 rung is allowed to take before `planTableau` escalates it.
        //
        // `singleStepRk4Limit` is an accuracy bound. Classic RK4 stays stable
        // along the negative real axis to about 2.785 and along the imaginary
        // axis to about 2.828, so a full-interval step of 1.25 is far inside
        // the stability region; what sets it is the measured sweep against an
        // independent 96-substep reference solve, which holds below -87 dB
        // relative error out to 2.35 and only leaves the reference near 2.97.
        // At 1.25 the sweep's worst case over every rate, cutoff and resonance
        // is -97.5 dB, and that worst case comes from the causal input
        // reconstruction rather than from the step size, so lowering the limit
        // further does not improve it.
        //
        // `halfStepRk4Limit` is a *stability* bound, and it is why the ladder
        // needs Merson underneath it rather than beside it: Merson's five-stage
        // region reaches about 3.55 on the negative real axis where classic
        // RK4 reaches 2.785, and the product grid's own 0.9*pi cap can put the
        // cascade's fastest closed-loop eigenvalue past the smaller of the two.
        // The suite's zero-input cap fixture finds the onset of a false limit
        // cycle at 2.66 to 3.00 per half step -- exactly where RK4's region
        // ends -- so the bound below is 2.0 per half step, 72% of that radius.
        // Merson runs those intervals for every rung; see
        // Docs/decisions.md for both measurements.
        static constexpr double singleStepRk4Limit = 1.25;
        static constexpr double halfStepRk4Limit = 4.0;
        // Bound on the cascade's fastest closed-loop eigenvalue, in units of
        // the small-signal pole. Four identical one-poles closed through a
        // gain of `feedback` put the loop roots at
        // `s/w = -1 + feedback^(1/4) * exp(i*(pi + 2*pi*m)/4)`, whose largest
        // magnitude is `sqrt((1 + q)^2 + q^2)` with `q = feedback^(1/4)/sqrt2`.
        // The stage capacitor spread scales `w` per stage, so the caller
        // supplies the largest stage pole rather than the nominal one.
        [[nodiscard]] static double closedLoopSpectralFactor(
            double feedback) noexcept;
        // `closedLoopSpectralFactor` at the sanitized feedback ceiling of
        // eight, which is the most any admissible loop gain can stretch the
        // small-signal pole. A step small enough to pass against this is
        // admissible whatever the resonance is, which is what lets
        // `planTableau` decide the common case without evaluating the factor
        // at all. The closed form is sqrt((1 + 2^(1/4))^2 + sqrt(2)): `q` at
        // feedback eight is 8^(1/4)/sqrt(2), which reduces to exactly
        // 2^(1/4).
        static constexpr double maximumClosedLoopSpectralFactor =
            2.491353317928156;
        // The tableau one interval actually runs, given the cheapest one its
        // mode allows, the largest stage pole the interval presents and the
        // largest loop gain it presents. `poleStep` is the normalized step
        // before the resonance term; the two are kept apart rather than
        // multiplied by the caller so the ceiling short circuit above can be
        // tried first. A non-finite `poleStep` fails every comparison and
        // therefore resolves to Merson, which is the safe answer.
        [[nodiscard]] static Tableau planTableau(
            VcfSolverMode mode, double poleStep, double feedback) noexcept
        {
            if (mode == VcfSolverMode::MersonHalfSteps)
                return Tableau::MersonHalf;
            // The ceiling short circuit: a step this small is admissible at any
            // resonance, so the common case never evaluates the factor.
            if (poleStep * maximumClosedLoopSpectralFactor
                    <= singleStepRk4Limit)
                return mode == VcfSolverMode::Rk4Single
                     ? Tableau::Rk4Full : Tableau::Rk4Half;
            const double normalisedStep =
                poleStep * closedLoopSpectralFactor(feedback);
            if (mode == VcfSolverMode::Rk4Single
                && normalisedStep <= singleStepRk4Limit)
                return Tableau::Rk4Full;
            return normalisedStep <= halfStepRk4Limit
                 ? Tableau::Rk4Half : Tableau::MersonHalf;
        }
        // The renderer's product-grid safety cap is 0.45 cycles per internal
        // sample. Apply the card's thermal spread before this numerical bound
        // so Unit Character cannot make the Merson solver see a larger
        // interval.
        static constexpr double maximumOmegaStep =
            2.8274333882308138; // 0.9*pi
        static constexpr double maximumInputReconstructionL1 =
            1.631131;

        void reset() noexcept;
        // A rate change retains physical charge and the most recent input
        // endpoint. Older uniformly-spaced samples belong to the old grid and
        // are collapsed under the engine's existing zero-gain transition.
        // Named previousStep/nextStep, not previousOmegaStep/nextOmegaStep,
        // because the .cpp definition reads and reassigns the member
        // previousOmegaStep in its body -- a same-named parameter would
        // shadow it there and silently change which value gets scaled.
        void retime(float previousStep, float nextStep) noexcept;
        // The resonance OTA's own input divider, as a coefficient on the
        // drive, so the pair can see the DIFFERENCE of its two inputs inside
        // one tanh instead of a linear feedforward outside it. Zero restores
        // the former split exactly. Set per voice from the engine; uniform
        // across voices in practice, but held per cascade so two plug-in
        // instances on different shapes cannot interfere.
        float inputCompensationCoefficient { 0.0f };
        // Whether the resonance return's headroom is the stage headroom
        // through the return's own divider (resonanceHeadroomFor) or the
        // 25 C constant. Set per voice from
        // EngineParameters::enableResonanceHeadroomTemperature.
        bool resonanceHeadroomFollowsStage { true };
        template <bool useCubicEarly = false>
        float process(float input, float omegaStep, float feedback,
                      float headroom = otaHeadroomVolts,
                      bool enableEarlyEffect = true,
                      float calibration = 0.70f,
                      const ControlTrajectory* trajectory = nullptr,
                      VcfTanhMode tanhMode = VcfTanhMode::Exact,
                      VcfSolverMode solverMode =
                          VcfSolverMode::MersonHalfSteps) noexcept;
#if defined(YOUKNOW_HAS_VCF_PAIR_SIMD)
        struct SettledLaneMeta
        {
            double input;
            double omega;
            double feedback;
            double headroom;
            bool constantTrajectoryOmega;
            bool constantTrajectoryFeedback;
            bool constantTrajectoryHeadroom;
            bool constantControls;
            Tableau tableau;
        };
        static bool checkSettledLane(
            const OtaCascade& cascade, float input, float omegaStep,
            float feedback, float headroom,
            const ControlTrajectory* trajectory, double earlyCeiling,
            SettledLaneMeta& meta) noexcept;
        static void resolveSettledControlAtNode(
            const OtaCascade& cascade, const SettledLaneMeta& meta,
            const ControlTrajectory* trajectory, std::size_t point,
            double& outOmega, double& outFeedback,
            double& outHeadroom, double& outLoopHeadroom) noexcept;
        static void finishSettledLane(
            OtaCascade& cascade, const SettledLaneMeta& meta,
            float& output) noexcept;
        static bool runSettledRk4Pair(
            OtaCascade& first, const SettledLaneMeta& meta0,
            OtaCascade& second, const SettledLaneMeta& meta1,
            bool applyEarlyEffect, double earlyAmount,
            float& firstOutput, float& secondOutput,
            const ControlTrajectory* firstTrajectory,
            const ControlTrajectory* secondTrajectory) noexcept;
        static bool runSettledMersonPair(
            OtaCascade& first, const SettledLaneMeta& meta0,
            OtaCascade& second, const SettledLaneMeta& meta1,
            bool applyEarlyEffect, double earlyAmount,
            float& firstOutput, float& secondOutput,
            const ControlTrajectory* firstTrajectory,
            const ControlTrajectory* secondTrajectory) noexcept;
        static void unpackSettledQuadStateAndControls(
            const std::array<OtaCascade*, 4>& cascades,
            const std::array<SettledLaneMeta, 4>& metas,
            std::array<protocodus::dsp::math::Float4, 4>& state,
            protocodus::dsp::math::Float4& resonanceCompensation,
            protocodus::dsp::math::Float4& resonanceOffset,
            std::array<protocodus::dsp::math::Float4, 4>& baseOffset,
            std::array<protocodus::dsp::math::Float4, 4>& stageScale,
            protocodus::dsp::math::Float4& h0Quad,
            protocodus::dsp::math::Float4& inQuad,
            protocodus::dsp::math::Float4& midQuad) noexcept;
        static bool runSettledRk4Quad(
            const std::array<OtaCascade*, 4>& cascades,
            const std::array<SettledLaneMeta, 4>& metas,
            Tableau sharedTableau,
            bool applyEarlyEffect, double earlyAmountDouble,
            std::array<float, 4>& outputs,
            const std::array<const ControlTrajectory*, 4>* trajectories) noexcept;
        static bool runSettledMersonQuad(
            const std::array<OtaCascade*, 4>& cascades,
            const std::array<SettledLaneMeta, 4>& metas,
            bool applyEarlyEffect, double earlyAmountDouble,
            std::array<float, 4>& outputs,
            const std::array<const ControlTrajectory*, 4>* trajectories) noexcept;
        // Settled shipping intervals resolve to either one full RK4 step or
        // two half steps (RK4 or Merson). Check once and dispatch cleanly into
        // the matched two-lane SIMD solver without redoing lane validation.
        static bool tryProcessSettledPair(
            OtaCascade& first, float firstInput, float firstOmegaStep,
            float firstFeedback, float firstHeadroom,
            OtaCascade& second, float secondInput, float secondOmegaStep,
            float secondFeedback, float secondHeadroom,
            bool enableEarlyEffect, float calibration,
            float& firstOutput, float& secondOutput,
            const ControlTrajectory* firstTrajectory = nullptr,
            const ControlTrajectory* secondTrajectory = nullptr) noexcept;
        static bool tryProcessSettledRk4Pair(
            OtaCascade& first, float firstInput, float firstOmegaStep,
            float firstFeedback, float firstHeadroom,
            OtaCascade& second, float secondInput, float secondOmegaStep,
            float secondFeedback, float secondHeadroom,
            bool enableEarlyEffect, float calibration,
            float& firstOutput, float& secondOutput,
            const ControlTrajectory* firstTrajectory = nullptr,
            const ControlTrajectory* secondTrajectory = nullptr) noexcept;
        // Keep the deeper Merson solve separate from the hot RK4 function.
        // It is tried only after that function rejects, and false likewise
        // leaves both cascades and output sentinels untouched.
        static bool tryProcessSettledMersonPair(
            OtaCascade& first, float firstInput, float firstOmegaStep,
            float firstFeedback, float firstHeadroom,
            OtaCascade& second, float secondInput, float secondOmegaStep,
            float secondFeedback, float secondHeadroom,
            bool enableEarlyEffect, float calibration,
            float& firstOutput, float& secondOutput,
            const ControlTrajectory* firstTrajectory = nullptr,
            const ControlTrajectory* secondTrajectory = nullptr) noexcept;
        // Four settled cards share one FP32 SIMD solve across RK4-full, RK4-half,
        // or Merson-half when every lane resolves to the same tableau. A rejected
        // group leaves every cascade and output sentinel unchanged.
        static bool tryProcessSettledQuad(
            const std::array<OtaCascade*, 4>& cascades,
            const std::array<float, 4>& inputs,
            const std::array<float, 4>& omegaSteps,
            const std::array<float, 4>& feedbacks,
            const std::array<float, 4>& headrooms,
            bool enableEarlyEffect, float calibration,
            std::array<float, 4>& outputs,
            const std::array<const ControlTrajectory*, 4>* trajectories = nullptr) noexcept;
        // Four settled Merson cards share one FP32 SIMD solve, bounded by the
        // 10 uV scalar-error regression. A rejected group leaves every
        // cascade and output sentinel unchanged.
        static bool tryProcessSettledMersonQuad(
            const std::array<OtaCascade*, 4>& cascades,
            const std::array<float, 4>& inputs,
            const std::array<float, 4>& omegaSteps,
            const std::array<float, 4>& feedbacks,
            const std::array<float, 4>& headrooms,
            bool enableEarlyEffect, float calibration,
            std::array<float, 4>& outputs) noexcept;
#endif

        [[nodiscard]] static double reconstructInput(
            double current, const std::array<double, 3>& history,
            double intervalPosition) noexcept;
        [[nodiscard]] static double clampOmegaStep(double value) noexcept;
        [[nodiscard]] static double zonedHermiteTanh(double value) noexcept;
        [[nodiscard]] static double zonedHermiteTanhUnchecked(
            double value) noexcept;
        [[nodiscard]] static double cubicEarlyTanh(double value) noexcept;
    };

    // Exact continuous trajectory of one 522 us VCF hold over an internal
    // interval. It is a value object: constructing it neither consumes the
    // converter cursor nor changes the official held target. That separation
    // lets the audio interval see a write at its fractional physical time
    // while the recovered firmware scheduler still polls it at the following
    // internal boundary.
    struct VcfHoldInterval
    {
        std::array<double, OtaCascade::controlNodePositions.size()> value {};
        float endpoint { 0.0f };
    };
    [[nodiscard]] static VcfHoldInterval exactVcfHoldInterval(
        float state, float target, bool hasEvent, double eventPosition,
        float eventTarget, double intervalSeconds) noexcept;
    // The same interval payload for a destination whose follower drives the
    // card through bare wire and resistors alone: the node holds its written
    // value and steps at the write, with no trajectory between the two.
    [[nodiscard]] static VcfHoldInterval steppedHoldInterval(
        float held, bool hasEvent, double eventPosition,
        float eventTarget) noexcept;

    // The same converter timing rule applies to every passive hold whose
    // post-write trajectory is modelled, including resonance's explicitly
    // voiced Step 11 companion trajectory. There can be at most one physical
    // write inside an internal interval, so one scalar payload is sufficient:
    // the firmware cursor still commits it at the next ordinary poll while
    // the analogue network sees it at the fractional physical time.
    struct PassiveHoldEventLatch
    {
        bool valid { false };
        bool nextPass { false };
        std::size_t ordinal { 0u };
        ConverterWrite write { ConverterDestination::Resonance, -1 };
        float target { 0.0f };
        double eventPosition { 0.0 };
    };

    [[nodiscard]] static double exactOnePoleHoldEndpoint(
        double state, float target, bool hasEvent, double eventPosition,
        float eventTarget, double intervalSeconds, double timeConstantSeconds,
        double fullIntervalDecay) noexcept;

    struct PwmHoldCoefficients
    {
        double firstDecay { 1.0 };
        double secondDecay { 1.0 };
        double firstToSecond { 0.0 };
    };
    struct PwmHoldState
    {
        double first { 0.0 };
        double second { 0.0 };
    };

    // Every member is derived solely from the negotiated host/internal rates.
    // Keeping the original expression types here lets process() consume the
    // exact same values without repeating exponentials and divisions for every
    // host block.
    double outputFiniteWetRatio_ { -1.0 };
    OutputJackLowPass::Coefficients outputFiniteWetPole_ {};
    float outputFiniteWetBandwidthBlend_ { 1.0f };
    struct ProcessingCoefficients
    {
        float vcfSlew { 0.0f };
        double internalIntervalSeconds { 0.0 };
        double voiceVcaDecay { 1.0 };
        double commonVcaTime { 1.0 };
        double commonVcaDecay { 1.0 };
        double subDecay { 1.0 };
        PwmHoldCoefficients pwmFullInterval {};
        float outputGlide { 0.0f };
        double scanPhasePerInternalSample { 0.0 };
        float outputBoundaryGain { 1.0f };
        float outputSlewMaxStep { 0.0f };
        float outputSummerBandwidthBlend { 1.0f };
        OutputJackLowPass::Coefficients outputSummerMagnitudePole {};
        OutputJackLowPass::Coefficients outputSummerMutedMagnitudePole {};
        float outputSummerMutedBandwidthBlend { 1.0f };
        float outputSummerMutedNoiseScale { 0.0f };
        float outputSummerNoiseScale { 0.0f };
        NoiseC41LowPass::Coefficients mainNoiseMagnitudePole {};
        float commonVcaNoiseScale { 0.0f };
        CommonVcaControlNoise::Coefficients commonVcaControlNoise {};
        OutputJackLowPass::Coefficients commonVcaOutputPole {};
    };
    [[nodiscard]] static PwmHoldCoefficients pwmHoldCoefficients(
        double intervalSeconds) noexcept;
    [[nodiscard]] static PwmHoldState advancePwmHold(
        PwmHoldState state, double target,
        const PwmHoldCoefficients& coefficients) noexcept;
    [[nodiscard]] static PwmHoldState exactPwmHoldEndpoint(
        PwmHoldState state, float target, bool hasEvent,
        double eventPosition, float eventTarget, double intervalSeconds,
        const PwmHoldCoefficients& fullIntervalCoefficients) noexcept;

    struct HighPass
    {
        // Double precision matters for the 1.38 Hz final coupling pole: at
        // high host rates a float state rounds to the input while a visible
        // residual is still present, leaving false DC instead of converging.
        double state { 0.0 };

        void reset() noexcept;
        float process(float input, float g, float shelfGain,
                      float highGain) noexcept;
    };

    // The half-band kernel is analytically zero at every even non-centre tap,
    // so 46 of its 95 entries contribute nothing. KaiserHalfband2xN<24, float, 2>
    // stores only the 24 symmetric odd-offset pairs + centre in a mirrored ring
    // and accumulates mirrored sample pairs without per-tap branches or wrap masks.
    struct HalfbandDecimator
    {
        using Impl = protocodus::dsp::oversampling::KaiserHalfband2xN<24, float, 2>;
        static_assert(Impl::kTaps == halfbandTaps, "halfband tap count mismatch");

        Impl impl {};

        HalfbandDecimator() noexcept;
        void load(const std::array<float, halfbandTaps>& kernel) noexcept;
        void reset() noexcept;
    };

    // Optional per-voice analogue variation, drawn once from a deterministic
    // seed so a given Unit Character setting always produces the same
    // instrument. Each field represents a plausible dispersion mechanism: the two
    // cutoff axes are the two per-voice trimmers -- one offsets the control
    // voltage, one scales it -- left imperfectly set; the amplifier gets a
    // control-hold offset and gain error because that path is analogue. It does
    // not reuse either as a BA662 signal-input offset: VR30 trims that separate
    // mechanism for minimum thump, whose calibrated residual is unmeasured;
    // and there is deliberately *no* envelope-rate error, because the
    // envelopes are computed digitally in the shared processor and are
    // therefore identical across voices. What differs between voices is the
    // analogue chain each envelope drives, not the envelope itself. The
    // distribution magnitudes remain voiced rather than measured residuals,
    // but the untrimmed legs now have an anchored bound: the module-board
    // legend (p. 12) prints every plain resistor as "R20J" -- J is +/-5 % --
    // and only the DCO range resistors as 1 % metal-oxide film, so the 3 %
    // classes on the sub leg (R101/R102), the noise leg (its series part is
    // unread on p. 13; R102 is Tr19's collector load, not this leg) and the
    // per-voice summer leg (R3) sit inside that 5 %; the ramp uses C54's own
    // G class (rampCapacitorToleranceClass).
    struct VoiceCard
    {
        DcoComponentTolerance dcoComponents {};
        float comparatorOffset { 0.0f };
        float cutoffOffsetError { 0.0f };
        float cutoffScaleError { 0.0f };
        float resonanceError { 0.0f };
        float vcaControlOffset { 0.0f };
        float vcaGainError { 0.0f };
        // C59's unity-passband TPT coefficient at this card's fixed service
        // temperature/input trim. Rebuilt on Character/gradient/rate edits,
        // never from the live warm-up clock; capacitor charge stays in Voice.
        float vcaInputCouplingG { 0.0001f };
        // Fixed once against this card's settled temperature, never
        // renormalized at its running temperature or a new played control.
        double vcaJunctionServiceEmitterAmps { 1.0 };
        double vcaJunctionHeadroomVolts { 1.0 };
        float vcaJunctionServiceGain { 1.0f };
        float vcaJunctionCelsius { 25.0f };
        float subLevelError { 0.0f };
        float noiseLevelError { 0.0f };
        // Per-card cutoff factor of the spatial gradient at the running
        // warm-up fraction (thermalFilterOmegaScaleFor). Refreshed with the
        // Johnson scales on the wall-clock control cadence and on every
        // Unit Character or gradient-switch edit; renderVoice then applies
        // it without rebuilding the exponent-derived card coordinate every
        // internal sample.
        double thermalFilterOmegaScale { 1.0 };
        // sqrt(T_card / 298.15 K) for the four independent resistor sources.
        // Refreshed on the existing wall-clock control cadence, including
        // idle cards; host block boundaries never resample this coordinate.
        float johnsonTemperatureScale { 1.0f };
        // Signal-path temperature values retain the exact per-sample warm-up
        // law. The service reference changes with Character/gradient edits;
        // the running values change whenever the float warm-up fraction does.
        float vcaServiceKelvin { 298.15f };
        float signalOtaHeadroom { 0.0f };
        float signalVcaDriveScale { 1.0f };
        float signalTemperatureFraction { -1.0f };
        // Fixed FREQ adjustment at the declared service temperature. Removes
        // the pole spread and static thermal contribution already absorbed
        // by each card's trimmer, before adding its final trim residual.
        float vcfServiceTrimCounts { 0.0f };
        float vcfServiceCvScale { 1.0f };
        float vcfServiceCvOffset { 0.0f };
        // The RES adjustment: the factor on this card's whole return that
        // puts its settled full-travel limit cycle on the procedure's
        // 4.8 Vp-p (EngineParameters::enableResonanceServiceTrim). 1 at Unit
        // Character 0 and with the adjustment switched off.
        float vcfServiceResonanceScale { 1.0f };
        // Cached resonanceFeedbackFor outputs for live RESO CV and the fixed
        // full-travel service reference (resonanceCv = 1.0f).
        float cachedResonanceCv { -1.0f };
        float cachedResonanceCalibration { -1.0f };
        float cachedResonanceServiceScale { -1.0f };
        std::uint8_t cachedResonanceMode { 0xffu };
        float cachedResonanceFeedback { 0.0f };
        float cachedFullResonanceCalibration { -1.0f };
        float cachedFullResonanceServiceScale { -1.0f };
        std::uint8_t cachedFullResonanceMode { 0xffu };
        float cachedFullResonanceFeedback { 0.0f };
        // How much of the aged-unit cutoff flattening this card takes: a
        // seeded uniform [0, 1] draw, so some cards drift little -- the
        // documented recalibration's qualitative pattern (most voices about a
        // quarter tone flat, one near dead-on) without fitting that single
        // unit's exact residuals. Consumed only when `aging` is nonzero.
        float agingWeight { 0.0f };
        // The precomputed aged cutoff shift in converter counts (zero unless
        // `aging` is raised), so the static count transform can stay pure.
        float agingCutoffCounts { 0.0f };
        float driftPhase { 0.0f };
        float driftValue { 0.0f };
        protocodus::dsp::math::Random driftRandom { 1u };
        // Per-stage input offsets *of the differential pairs*, in volts at
        // the pair. The cascade's arithmetic runs in module-node volts, where
        // the pair sees everything through the anchored 560/68560 divider, so
        // the transfer into the filter divides by `stageAttenuation` -- a
        // 1.5 mV pair offset stands 183.6 mV tall in node coordinates. An
        // earlier revision handed these to the node unconverted, which shrank
        // the documented mechanism 122x into inaudibility.
        std::array<float, 4> vcfStageOffsets { 0.0015f, -0.0012f, 0.0018f, -0.0010f };
        // The resonance BA662's input offset, in volts at its pair. No service
        // step nulls it -- VR30/R112 null only the voice VCA -- so the card's
        // resonance control current carries gm*V_os into stage one and a RES
        // change moves the loop's DC operating point. Rohm's BA6110 sibling
        // sheet lists "Low offset voltage (VIO = 3 mV max)" among its
        // features; its distortion-reduction diodes do not change the input
        // pair's offset class, and the BA662 itself publishes no typical.
        // The span is voiced at the IR3109 stage draw's 1.5 mV, half that
        // sibling maximum; the population mean is zero, so the whole term
        // belongs to Unit Character. Same-part evidence puts it high but
        // inside bounds: Open Music Labs measured two original BA662As at 250
        // and 30 uV (https://synthcube.com/open-music-labs-ba662-ota-clone/),
        // and Alfa's pin-compatible AS662D sheet (2022 v2, p. 2, SHA-256
        // a3a0119297390952b0ea2ae526738f215af14d07c6c754fe327d4a604b543fba,
        // https://www.alfatriode.lv/eng/sc/AS662D.pdf) gives 250 uV maximum,
        // 700 uV for its unselected grade, at 5 uA, plus up to 1 mV of change
        // over 5-500 uA. No Rohm BA662 sheet has been located. BA6110FS
        // datasheet, SHA-256
        // a8e11b2ef9a2bc8879e85242ba64a8d487e0f1c1e794c8680bd2ab227ec2c6e8:
        // https://www.datasheetarchive.com/pdf/download/distributors/Datasheets-308/4668.pdf
        float resonanceOtaOffset { 0.0f };
        // Signed, unbiased draw for each stage's integrating capacitor.
        std::array<float, 4> vcfStageGErrors {};
        struct IslandCache
        {
            float character {};
            float vcaHeadroom { 1.0f };
            float serviceGain { 1.0f };
            float kelvin { 298.15f };
            float serviceLoopHeadroom { 1.0f };
            float peakTailAmps {};
            float johnsonScale { 1.0f };
            float compensation {};
            float resonanceOffset {};
            std::array<float, 4> offset {};
            std::array<float, 4> gScale { 1.0f, 1.0f, 1.0f, 1.0f };
            std::uint32_t flags {};
            VcfTanhMode tanhMode { VcfTanhMode::Exact };
            VcfSolverMode solverMode {};
            float temperatureFraction { -1.0f };
            bool valid { false };
        } islandCache {};
    };

    struct SteadyDcoCycle
    {
        double periodSeconds, resetSeconds, slopeVoltsPerSecond, peakVolts;
        double troughVolts { 0.0 }, resetTargetVolts { 0.0 }, resetTauSeconds { 0.0 };
    };

    struct SteadyDcoMemo
    {
        // These describe only the periodic mean/duty calculation. The live
        // PIT edges, capacitor voltage and waveform corrections stay uncached.
        struct Inputs
        {
            double periodSamples {}, sampleRate {}, clockRatio {};
            float heldCv {}, rampScale {}, character {};
            DcoRange range { DcoRange::Eight };
            int card {};
            bool stopped {}, physicalReset {};
            double gateSeconds {}, dischargeOhms {}, clampVolts {};
            // Spelled out because the embedded C++17 build has no defaulted
            // comparison; every member above takes part.
            bool operator==(const Inputs& other) const noexcept
            {
                return periodSamples == other.periodSamples
                    && sampleRate == other.sampleRate
                    && clockRatio == other.clockRatio
                    && heldCv == other.heldCv
                    && rampScale == other.rampScale
                    && character == other.character
                    && range == other.range
                    && card == other.card
                    && stopped == other.stopped
                    && physicalReset == other.physicalReset
                    && gateSeconds == other.gateSeconds
                    && dischargeOhms == other.dischargeOhms
                    && clampVolts == other.clampVolts;
            }
        };
        Inputs inputs {};
        SteadyDcoCycle cycle {};
        bool valid {}, meanValid {}, dutyValid {};
        float mean {}, threshold {}, duty {};
        bool resetCacheValid { false };
        int resetCardIndex { -1 };
        float resetCalibration {};
        double resetGateSeconds {};
        double resetDischargeOhms {};
        double cachedTau {};
        double cachedLoss {};
        bool dutyLogCacheValid { false };
        double dutyLogX {};
        double dutyLogVal {};
    };

    // Physical controls at the INPUT timestamp, delayed with the existing
    // reconstruction FIR. Seven nodes retain converter-event curvature;
    // piecewise linear subdivision never overshoots their physical bounds.
    struct VoiceFilterIslandContext
    {
        std::array<float, 7> omega {}, feedback {};
        std::array<float, 4> gScale {}, offset {};
        float headroom { 1.0f }, gain {}, character {}, inputScale { 1.0f };
        float couplingG {}, vcaHeadroom { 1.0f }, serviceGain { 1.0f };
        float kelvin { 298.15f }, serviceLoopHeadroom { 1.0f };
        float peakTailAmps {}, johnsonScale { 1.0f };
        float resonanceOffset {}, compensation {};
        VcaControlReconstruction vcaControl {};
        enum Flag : std::uint32_t {
            Early = 1u, FollowHeadroom = 2u, Johnson = 4u, Shot = 8u,
            Mirror = 16u, TailMirror = 32u, EvidenceVca = 64u,
            Saturate = 128u, CubicEarly = 256u, ShotFrame = 512u,
            UniformOmega = 1024u, UniformFeedback = 2048u
        };
        std::uint32_t flags {};
        VcfTanhMode tanhMode { VcfTanhMode::Exact };
        VcfSolverMode solverMode {};
        [[nodiscard]] bool has(Flag flag) const noexcept { return (flags & flag) != 0; }
    };

    struct Voice
    {
        bool active { false };
        bool keyDown { false };
        bool sustained { false };
        bool releasing { false };
        // Whether this slot belongs to the current Unison stack. A polyphonic
        // release tail left over from before the mode changed is still active
        // and still has a root note, so without this it would be swept into the
        // next unison retarget and resurrected on a key it never played.
        bool unisonMember { false };
        // The voice CPU takes its Mode-3 control-word path only for a different
        // pitch on a voice whose key/sustain run bits are both clear. This
        // request is consumed when the voice's converter turn arrives, never
        // synchronously at the host MIDI event. Mode programming then forces
        // the explicitly stored 82C53 OUT high; only low-to-high discharges C54.
        bool dcoResetPending { true };
        bool dcoSyncSubPending { false };
        // The retired card is advancing only its free-running state (DCO
        // PIT/ramp, sub-divider level, render scale, card noise) through the
        // cheap freewheel path rather than the full render whose output the
        // engine discards anyway. Set only under the fast VCF tanh modes;
        // Exact keeps the established always-on card render. Waking resumes
        // from the retained support state rather than flushing it -- measured
        // closer to the always-rendered reference. The slow C56/C50 state is
        // the exception: freewheel follows the comparator's endpoint waveform
        // so a switch edit cannot leave a false long transient.
        bool freewheeling { false };
        // The assigner's note-memory table and the voice CPU's pitch byte are
        // separate RAM. A POLY-button handler clears the former, but the
        // latter -- and the portamento integrator it drives -- keep running.
        bool hasAllocatorHistory { false };
        bool hasVoicePitchHistory { false };
        int rootMidi { -1 };
        int cardIndex { 0 };
        std::uint64_t generation { 0 };
        // When this slot last released its key, on the shared generation
        // counter. The assigner prefers the slot that has been free longest.
        std::uint64_t releaseStamp { 0 };
        float velocity { 0.0f };
        float currentMidi { 60.0f };
        float targetMidi { 60.0f };
        // The last physical key this slot sounded, before transpose. The
        // assigner stores keyboard-note identity; transpose is added only to
        // the pitch message sent to the voice board.
        int lastRootMidi { -1 };
        // The last pitch byte received by the voice CPU, after transpose. Its
        // oscillator-reset comparison lives in this domain, not in the
        // assigner's physical-key domain above.
        int lastVoiceMidi { -1 };
        float glideSemitonesPerScan { 0.0f };
        // Dimensionless physical interval omega*dt for the current cutoff.
        // Unlike the former TPT coefficient this is consumed directly by the
        // continuous-time RK step and therefore needs no tan/atan round trip.
        float filterOmegaStep { 0.1f };
        // The counts and calibration feedback `filterOmegaStep` was last
        // solved for. The latter is the card's fixed full-RES setting by
        // default, or the live loop gain for the legacy dynamic comparison.
        // Both are compared for exact equality, so this memo cannot return
        // anything the chain would not have recomputed; a sentinel that no
        // real count can equal forces the first solve. The internal rate is
        // not part of the key because a rate change rebuilds voice state.
        float cutoffChainCounts { -1.0e30f };
        float cutoffChainFeedback { -1.0e30f };
        // Converter counts and control voltages, before and after the sample
        // and hold's own slew. The staircase the scan writes is smoothed by a
        // real time constant on each hold capacitor, so modulation arrives
        // rounded rather than stepped. Only pitch, cutoff and ENV/GATE VCA are
        // per-card holds; PWM, sub and noise are shared converter outputs kept
        // on the engine below.
        float cutoffCountsTarget { 0.0f };
        float cutoffCounts { 0.0f };
        float vcaControlTarget { 0.0f };
        // Equivalent settled CV u, mapped to C58 voltage by the coupled
        // circuit's q(u). The linear comparison uses u directly. Double
        // precision keeps very slow tails moving at high internal rates after
        // their float-sized increment falls below half an ULP of this state.
        double vcaControl { 0.0 };
        VcaControlReconstruction vcaControlInterval {};
        // Thermal Tr20 path retains actual C58 charge independently of the
        // temperature-dependent equivalent settled CV above.
        double vcaJunctionCharge { 0.0 };
        bool vcaJunctionChargeInitialised { false };
        VcaJunctionTemperatureCircuit::CurrentCache vcaJunctionCurrentCache {};
        // Oscillator compensation hold in the firmware's unshifted 12-bit DAC
        // code. Ideal acquisition occurs at the physical converter timestamp;
        // its current changes immediately while capacitor voltage is retained.
        // The timer count steps independently of this analog state.
        float dcoCvTarget { 256.0f };
        float dcoCv { 256.0f };
        // A physical card computes one paired PIT/CV transaction at T-389.
        // The PIT bytes then run independently; only this captured hold target
        // is committed when the converter cursor reaches T.
        bool dcoPitchTransactionValid { false };
        bool dcoPitchTransactionColdStart { false };
        float dcoPitchTransactionCvTarget { 256.0f };
        std::uint16_t attackIncrement { envelopePeak };
        std::uint16_t decayMultiplier { 0x8000u };
        std::uint16_t releaseMultiplier { 0x8000u };
        float feedback { 0.0f };
        float vca { 0.0f };
        // VoiceVcaControlLaw::gain(vcaControl) alone, before updateVoiceAudio
        // folds in the per-card gain error to produce `vca` above. The main
        // scan loop's post-render silence check compares against this same
        // law on the same vcaControl a moment later; caching it here spares
        // that check the lookup updateVoiceAudio already paid for every
        // active voice, every internal sample.
        float vcaGain { 0.0f };
        // VR27 is an input attenuator, not an output one: p. 13 puts it
        // between C59 off pin 3 VCF OUT and pin 9 VCA IN, through R108. A card
        // trimmed hot therefore drives its BA662 pair harder rather than
        // scaling what the pair already produced, so this rides ahead of
        // VoiceVcaSignalLaw and `vca` carries only the control law.
        float vcaInputTrim { 1.0f };
        float pulseDuty { 0.5f };
        // Physical comparator threshold. `pulseDuty` remains the public/
        // diagnostic nominal duty, but its endpoint clamps lose reachable
        // thresholds on low-amplitude ramps and the actual -0.8 V Pulse-Off
        // write. Keeping volts also survives a renderScale change mid-sample.
        float pulseThresholdVolts { 6.0f };
        bool pulsePinnedHigh { false };
        // Selected R*C charging scale, refreshed on Character/RANGE edits.
        // Voltage coordinates are reprojected to retain the capacitor state.
        // The retired fast path consumes the same cached component values.
        float rampCurrentScale { 1.0f };
        // Comparator service coordinate remains the nominal 8' B-2 0x5400
        // reference. RANGE, clock and live temperature never re-trim it.
        float rampServiceScale { 1.0f };
        // PWM is a moving comparator threshold, not a pulse oscillator whose
        // edge position is frozen for one sample.  Retaining the previous
        // threshold lets renderVoice solve crossings caused by both the ramp
        // and the slewing hold voltage; without it, deep PWM can skip an edge
        // and leave a full extra pulse cycle in the output.
        float previousPulseThresholdVolts { 6.0f };
        bool previousPulsePinnedHigh { false };
        bool pulseThresholdPrimed { false };

        float energy { 0.0f };
        protocodus::dsp::math::Random noiseRandom { 1u };
        OtaShotNoise::Random filterShotRandom {}, vcaShotRandom {};
        OtaShotNoise::Cache filterShotCache {};
        // The island frame whose first local interval last refreshed
        // filterShotCache; -1 when no frame owns it.
        std::int64_t filterShotFactorFrame { -1 };
        Envelope envelope {};
        Dco dco {};
        OtaCascade filter {};
        // C56/C50, the per-voice module-input coupling. It stands between the
        // summed WAVE node and pin 1 VCF IN, so no mixer DC reaches the
        // filter core or the voice VCA behind it.
        HighPass moduleCoupling {};
        CoupledSubMixer coupledMixer {};
        // C59, the per-voice coupling out of pin 3 VCF OUT and into pin 9
        // VCA IN. The filter core makes DC of its own -- stage offsets and the
        // duty-asymmetric pulse the cascade only partly removes -- and this is
        // the capacitor that stops the envelope from multiplying it.
        HighPass vcaInputCoupling {};
        VoiceVcaAntialias vcaAntialias {};
        VoiceRateIsland<VoiceFilterIslandContext> filterIsland {};
        // Present-time control endpoints are distinct from the delayed
        // cascade's local-step history. No second physical cascade is kept.
        float islandPreviousOmega {}, islandPreviousFeedback {}, islandPreviousHeadroom { 1.0f };
        CutoffReconstruction islandCutoffReconstruction {};
        float islandCutoffDrift {};
        float islandCouplingBase { -1.0f }, islandCouplingLocal {};
        float islandLastInput {};
        double islandBaseRate {};
        int islandFactor { 1 };
        bool islandControlPrimed {}, islandWarmStart {};
        // Under CircuitRate::Normal an idle physical card rests its island
        // (restVoiceFilterIsland): its filter and C59 keep running on the
        // internal grid and its noise streams keep their chronology, while
        // the closed amplifier and the island's local histories are idle.
        bool islandResting {};

        // The pin 9 node itself, held after each internal sample: the value
        // the voice VCA multiplies, in volts. It is what the service
        // procedure's VR30/R112 null is adjusted against, and the DC
        // regression reads it here rather than inferring it from the mix,
        // where three further couplings have already removed any DC.
        float vcaInputVolts { 0.0f };
        mutable SteadyDcoMemo steadyDcoMemo {};
        struct ComparatorTrim
        {
            float serviceScale {}, character {}, volts {};
            int card { -1 };
        } comparatorTrim {};
    };

    static EngineParameters sanitise(const EngineParameters& parameters) noexcept;
    static float hashBipolar(std::uint32_t value) noexcept;
    [[nodiscard]] float gaussianFromNoiseState() noexcept;
    // The oversampled lookup addStep and addSlope both walk: same ring index,
    // same subsample offset, same clamp/lerp arithmetic, only the table
    // differs. Solved once here so the two callers stop repeating the
    // identical interpolation for every ring sample of every event.
    [[nodiscard]] static float interpolatedCorrectionSample(
        const std::array<float, correctionTableLength>& table,
        int ringIndex, float offset) noexcept;
    // `height` is a value discontinuity (the comparator and divider edges);
    // `slopeStep` is a per-sample slope discontinuity, which is what the
    // integrator's finite-slope reset is at each of its two corners.
    // `samplesAgo` locates the event inside the sample just rendered.
    void addStep(BandlimitedTrack& track, float height,
                 float samplesAgo) const noexcept;
    void addSlope(BandlimitedTrack& track, float slopeStep,
                  float samplesAgo) const noexcept;
    // Start the configured or compatibility C54 discharge on a verified positive
    // M82C53 OUT edge and clock the sub flip-flop at the same timestamp.
    void beginDcoDischarge(Voice& voice, double samplesAgo,
                           bool addCorrections) noexcept;
    void beginDcoCharge(Voice& voice, double samplesAgo,
                        bool addCorrections) noexcept;
    [[nodiscard]] std::int32_t aftertouchDcoLfoPitchWordOffset(
        std::uint16_t accumulator, bool positivePolarity) const noexcept;
    void writeDcoMode3Control(Voice& voice, double clocksToNextInputEdge,
                              double samplesAgo,
                              bool addCorrections) noexcept;
    void prestageDcoPitchTransaction(Voice& voice,
                                     double clocksToNextInputEdge,
                                     double samplesAgo,
                                     bool addCorrections) noexcept;
    void programDcoCount(Voice& voice, std::uint32_t count,
                         bool writesControlWord) noexcept;
    void beginRangeClockTransition(DcoRange previous,
                                   DcoRange next) noexcept;
    [[nodiscard]] double rangeClockClocksToNextFallingEdge(
        double elapsedSeconds, DcoRange range) const noexcept;
    void advanceRangeClock(DcoRange range) noexcept;
    void updateActiveDcoPeriod(Dco& dco, DcoRange range) noexcept;
    void advanceDcoPitAndRamp(Voice& voice, DcoRange range,
                              float previousThresholdVolts,
                              float thresholdVolts,
                              bool previousPinnedHigh,
                              bool pinnedHigh,
                              bool addCorrections) noexcept;
    void advanceDcoPitAndRampSlow(Voice& voice, DcoRange range,
                                  double intervalSeconds,
                                  double eventToleranceSeconds,
                                  bool serialReplay, double pitClockHz,
                                  double thresholdStart, double thresholdEnd,
                                  double thresholdSlope,
                                  bool comparatorPinnedForInterval,
                                  bool addCorrections,
                                  unsigned serialEventCount) noexcept;
    // Fraction of the ramp's full excursion consumed by the finite-slope reset
    // at a given period, clamped so a very high note cannot invert the ramp.
    static float resetFraction(double periodSeconds) noexcept;
    [[nodiscard]] static double dcoPositiveBaseRail(
        double totalRampScale) noexcept;
    void buildHalfbandKernel() noexcept;
    [[nodiscard]] static const CorrectionTables& correctionTables() noexcept;
    void buildVoiceCards() noexcept;
    // Copies each card's IR3109 per-stage trims -- input offset voltage and
    // integrating-capacitor tolerance -- into its voice, scaled by Unit
    // Character. Both are fixed properties of a card and the amount only moves
    // when the panel does, so this is called where those change, not from the
    // audio path.
    void refreshVoiceCardStageTrims() noexcept;
    void refreshVoiceCardThermalScales() noexcept;
    void refreshVoiceCardSignalTemperature(int cardIndex) noexcept;
    void refreshCardJohnsonTemperatureScales() noexcept;
    void refreshVoiceCardServiceTrims() noexcept;
    void refreshVoiceVcaCoupling() noexcept;
    void refreshVoiceRampCurrentScales() noexcept;
    void refreshAgedUnitState() noexcept;
    // One internal sample of chassis warm-up: the wall-clock timer and the
    // exponential the voices read. The render loop's only way to advance it,
    // so a fixture that drives it directly drives exactly what audio does.
    void advanceThermalWarmup() noexcept;
    // One internal sample of the rail's ripple phasor, beside the warm-up
    // clock: the volts the cutoff reads off the rail this interval.
    void advanceRailRipple(const EngineParameters& parameters) noexcept;
    // One drift-cadence step of every converter hold's leakage ramp, in
    // each hold's own units, over the seconds the step spans.
    void applyConverterHoldDroop(const EngineParameters& parameters,
                                 float seconds) noexcept;
    // The OTA headroom the cascade is solved with on one card, in module-node
    // volts: 2 Vt(T) / stageAttenuation at the chassis temperature the warm-up
    // clock has reached, plus this card's place in the spatial gradient.
    [[nodiscard]] float dynamicOtaHeadroomVolts(
        const EngineParameters& parameters, int cardIndex) const noexcept;
    [[nodiscard]] static float voiceCardCelsius(
        const EngineParameters& parameters, int cardIndex,
        float warmupFraction) noexcept;
    [[nodiscard]] float voiceVcaThermalDriveScale(
        const EngineParameters& parameters, int cardIndex) const noexcept;
    void initialiseVoiceVcaJunctionCharge(Voice& voice) noexcept;
    // The jack board's temperature: the chassis warm-up the cards read,
    // without their spatial gradient, because it is not a voice card. Unit
    // Character scales the rise exactly as dynamicOtaHeadroomVolts does.
    // Resampled once per converter pass, so the level it drives is a
    // function of the internal sample grid rather than of the host's block
    // partition. 25 C until the first pass boundary, which is the data
    // book's own condition.
    float jackBoardCelsius_ { 25.0f };
    // sqrt(T_jack / 298.15 K) on the output stage's resistor floors, exactly
    // as johnsonTemperatureScale is on the cards': Johnson noise power is
    // proportional to absolute temperature, and the data book's 25 C is
    // where the densities are stated. Resampled with jackBoardCelsius_.
    float jackBoardJohnsonScale_ { 1.0f };
    void refreshJackBoardTemperature(
        const EngineParameters& parameters) noexcept;
    [[nodiscard]] float applyCommonVcaControlNoise(float signal,
        const EngineParameters& parameters) noexcept;
    [[nodiscard]] float jackBoardCelsius(
        const EngineParameters& parameters) const noexcept;
    void noteOnInternal(int midiNote, float velocity) noexcept;
    // Assigns a note already present in the held-key table. Kept separate from
    // noteOnInternal so a POLY-mode rebuild does not count the physical key a
    // second time.
    void assignHeldNote(int midiNote, float velocity) noexcept;
    // B-2's serial Voice On/Off handlers discard their interrupt return by
    // replacing SP and jumping to the start of the voice-board loop. Model
    // that loop restart at the logical command boundary while leaving the
    // still-unresolved serial wire phase and NMOS interrupt-entry delay out.
    void finishProtectedPitWritesBeforeSerialVoiceCommand() noexcept;
    void restartVoiceBoardScanAfterSerialVoiceCommand() noexcept;
    void refreshFirmwareDcoTiming() noexcept;
    void noteOffInternal(int midiNote) noexcept;
    [[nodiscard]] static bool pitchChangeRequestsDcoReset(
        const Voice& voice, int voiceMidi) noexcept;
    void initialiseVoice(Voice& voice, int slot, int midiNote,
                         float velocity) noexcept;
    void silenceVoice(Voice& voice) noexcept;
    [[nodiscard]] bool anyVoiceRunning() const noexcept;
    void rearmLfoDelay() noexcept;
    // Empties only the blocks whose state depends on the internal processing
    // rate. The final host-rate coupling capacitors survive an HQ rebuild.
    void clearRateDependentOutputPath(
        bool preserveFreeRunningState = false) noexcept;
    // Empties everything downstream of the voices, including those coupling
    // capacitors, for reset and hard-stop semantics.
    void clearOutputPath() noexcept;
    // Glide rate for the eight-bit performance-control code, in 1/256-
    // semitone units per converter scan.
    [[nodiscard]] static float glideStepPerScan(float portamento) noexcept;
    // Memoized wrapper around glideStepPerScan(): PORTAMENTO is the one shared
    // performance control, so every sounding voice's Pitch write resolves the
    // same table lookup from it. See the note beside glideLawPortamento_.
    [[nodiscard]] float resolveGlideStepPerScan(float portamento) noexcept;
    // Lift the key on one slot: sustain it if the pedal is down, release it
    // otherwise. Every path that lets go of a note goes through here.
    void releaseVoiceKey(Voice& voice) noexcept;
    // Hand a slot out of the Unison stack, releasing it as if its key had been
    // let go. Used when the voice count shrinks below the stack that is
    // already sounding.
    void dropFromUnison(Voice& voice) noexcept;
    int findVoiceForNote(int midiNote) const noexcept;
    int allocateVoice(int midiNote) noexcept;
    // True only for the physical-key bit's low-to-high transition. Repeated
    // MIDI Note Ons are counted so their matching offs remain balanced, but
    // do not retrigger the assigner or envelope.
    bool rememberHeldNote(int midiNote, float velocity) noexcept;
    // Highest key still physically held, or -1. After the assigner clears and
    // rescans its key table, scan order gives the highest held note priority in
    // Solo Unison.
    [[nodiscard]] int highestHeldNote() const noexcept;
    [[nodiscard]] int newestHeldNote() const noexcept;
    [[nodiscard]] bool usesSingleVoiceLastNotePriority() const noexcept;
    // POLY-button changes gate current assignments and clear only allocator
    // state immediately. The keyboard is rescanned after the next complete
    // converter boundary, so the voice CPUs can observe gate-off first.
    void beginVoiceAssignmentRescan() noexcept;
    void completeVoiceAssignmentRescan() noexcept;
    // True only for a held-key bit's final high-to-low transition. An off for
    // a key whose bit is already clear is ignored completely.
    bool forgetHeldNote(int midiNote) noexcept;
    void clearHeldNotes() noexcept;
    // One complete voice update, retained as a narrow test seam. Realtime
    // processing calls the split destination methods through the recovered
    // converter queue below.
    [[nodiscard]] std::uint32_t updateVoiceScan(
        Voice& voice, const EngineParameters& parameters) noexcept;
    void refreshFirmwareControlTrace(bool initialise = false) noexcept;
    void advanceFirmwareControlEvents(double phase) noexcept;
    [[nodiscard]] float firmwareConverterTarget(const ConverterWrite&) const noexcept;
    void updateVoiceEnvelope(
        Voice& voice, const EngineParameters& parameters) noexcept;
    void updateEnvelopeBeforeConverterWrite(
        const ConverterWrite& write, const EngineParameters& parameters) noexcept;
    void updateVoicePortamento(
        Voice& voice, const EngineParameters& parameters) noexcept;
    void updatePortamentoBeforeConverterWrite(
        const ConverterWrite& write, const EngineParameters& parameters) noexcept;
    [[nodiscard]] std::uint32_t updateVoicePitch(
        Voice& voice, const EngineParameters& parameters) noexcept;
    void updateVoiceVcfTarget(Voice& voice,
                              const EngineParameters& parameters) noexcept;
    [[nodiscard]] float voiceVcfTarget(
        const Voice& voice, const EngineParameters& parameters) const noexcept;
    void updateVoiceVcaTarget(Voice& voice,
                              const EngineParameters& parameters) noexcept;
    void inhibitEnvelopeHold() noexcept;
    void beginEnvelopeHoldAcquisition(int slot, float target) noexcept;
    void advanceEnvelopeHolds(double seconds, const EngineParameters& parameters) noexcept;
    [[nodiscard]] double envelopeMuxInhibitPhase(std::size_t ordinal) const noexcept;
    void advanceEnvelopeHoldControls(double phase, double phaseStep,
        bool hasEnable, int slot, float target, double enablePosition,
        const EngineParameters& parameters) noexcept;
    [[nodiscard]] float voiceVcaTarget(
        const Voice& voice, const EngineParameters& parameters) const noexcept;
    // The velocity extension's one gain. The modelled hardware has no velocity
    // input at all, so `velocityDepth` is 0 by default and this is identically
    // 1.0f -- a multiply by exactly one, which leaves the faithful render bit
    // for bit where it was. When a player turns it up it scales both places a
    // note's dynamics reach: the amplifier control and the envelope's own
    // amount into the filter.
    [[nodiscard]] static float velocityGain(
        const EngineParameters& parameters, const Voice& voice) noexcept;
    void performConverterWrite(const ConverterWrite& write,
                               const EngineParameters& parameters,
                               const float* passiveHoldTargetOverride = nullptr) noexcept;
    [[nodiscard]] static bool isPassiveHoldWrite(
        const ConverterWrite& write) noexcept;
    [[nodiscard]] float passiveHoldWriteTarget(
        const ConverterWrite& write,
        const EngineParameters& parameters) const noexcept;
    [[nodiscard]] bool latchUpcomingPassiveHoldEvent(
        double phase, double phasePerInternalSample,
        const EngineParameters& parameters) noexcept;
    void scheduleUpcomingDcoPitchPrestages(
        double phase, double phasePerInternalSample) noexcept;
    // Shared converter destinations are computed once per pass. Their proven
    // ownership is modelled; their individual RC constants and physical write
    // offsets are not yet known.
    void updateSharedScan(const EngineParameters& parameters) noexcept;
    // Called at the internal sample rate: turns continuously slewed analogue
    // control voltages into filter and amplifier coefficients without making
    // their bandwidth depend on the HQ factor.
    void updateVoiceAudio(Voice& voice, const EngineParameters& parameters) noexcept;
    // The two per-card tolerance transforms updateVoiceAudio applies to the
    // settled control voltages are also what renderVoice must reapply to the
    // interior nodes of an exact held-interval reconstruction, so both call
    // through here rather than risk the two paths drifting apart.
    [[nodiscard]] static float resonanceFeedbackFor(
        float resonanceCv, const VoiceCard& card, float calibration,
        bool circuitDerivedShape, bool softJunction = false) noexcept;
    [[nodiscard]] static float cachedResonanceFeedbackFor(
        float resonanceCv, VoiceCard& card, float calibration,
        bool circuitDerivedShape, bool softJunction = false) noexcept;
    [[nodiscard]] static float cutoffAnalogCounts(
        float cutoffCounts, const VoiceCard& card, float calibration,
        float powerSupplyDroop) noexcept;
    // The ramp charging-current tolerance updatePulseComparator solves the
    // comparator threshold against is the identical per-card scale
    // renderVoice applies to the rendered ramp amplitude; shared here so the
    // two cannot drift apart the way resonanceFeedbackFor/cutoffAnalogCounts
    // above were split out to prevent.
    [[nodiscard]] static float rampCurrentScaleFor(
        const VoiceCard& card, float calibration, DcoRange range) noexcept;
    [[nodiscard]] static double dcoChargingSlope(
        float heldCode, DcoRange range) noexcept;
    [[nodiscard]] float dcoLaunchScale(const Voice& voice) const noexcept;
    void updateDcoHeldCv(Voice& voice, float code, double samplesAgo = 1.0,
                         bool addCorrections = true) noexcept;
    void refreshDcoResetTrajectory(Voice& voice) noexcept;
    [[nodiscard]] double dcoCorrectionSlope(double slope) const noexcept;
    void addDcoSlope(Voice& voice, double slopeStep, double samplesAgo) noexcept;
    void addDcoResetCurvature(Voice& voice, double slopeAtStart,
                             double elapsed, double seconds) noexcept;
    [[nodiscard]] SteadyDcoCycle steadyDcoCycle(const Voice& voice) const noexcept;
    [[nodiscard]] float steadyDcoPulseDuty(const Voice& voice) const noexcept;
    [[nodiscard]] float steadyDcoSawMean(const Voice& voice) const noexcept;
    [[nodiscard]] float sawWaveNodeOffset(
        const EngineParameters& parameters) const noexcept;
    // The PWM comparator is physical and free-running even behind a shut VCA,
    // so it follows the shared held threshold for inactive cards as well.
    void updatePulseComparator(Voice& voice,
                               const EngineParameters& parameters) noexcept;
    [[nodiscard]] static bool pulseMixEnabled(
        bool requested, float duty, bool couplePinnedLevel) noexcept;
    [[nodiscard]] float pulseWaveNodeMean(
        const Voice& voice, const EngineParameters& parameters) const noexcept;
    [[nodiscard]] float subWaveNodeMean(
        const Voice& voice, const EngineParameters& parameters) const noexcept;
    void primeVoiceWaveNode(Voice& voice,
                            const EngineParameters& parameters) noexcept;
    void primeStartupVoiceWaveNodes(
        const EngineParameters& parameters) noexcept;
    void updateSharedHighPass(const EngineParameters& parameters) noexcept;
    void refreshHighPassBoostParts() noexcept;
    [[nodiscard]] float processMainNoiseSource(
        float rawNoise, float level, bool levelBeforeC41) noexcept;
    struct VoiceFilterFrame
    {
        struct Uninit {};
        VoiceFilterFrame() noexcept
            : shotNoiseOrigin {}, shotNoiseInput {}, shotNoiseOmega {}, shotNoiseFeedback {}, shotNoiseHeadroom {},
              trajectory {}
        {}
        explicit VoiceFilterFrame(Uninit) noexcept {}
        OtaShotNoise::Vector shotNoiseOrigin;
        double shotNoiseInput, shotNoiseOmega, shotNoiseFeedback, shotNoiseHeadroom;
        // Island frame of this local interval when its shot-noise factor may
        // be shared within the frame (-1 otherwise), and whether this is the
        // frame's first interval, which refreshes the factor.
        std::int64_t shotFactorFrame { -1 };
        bool shotFactorRefresh { true };
        float input { 0.0f };
        float omegaStep { 0.0f };
        float headroom { 0.0f };
        OtaCascade::ControlTrajectory trajectory;
        bool hasTrajectory { false };
        bool needsFilter { false };
    };
    void advanceVoiceVcaJunctionPairs(
        const EngineParameters& parameters, double dt,
        bool hasVcaEvent, int eventSlot, bool reconstructVca,
        std::array<bool, hardwareVoices>& outReady,
        std::array<double, hardwareVoices>& outCharge,
        std::array<double, hardwareVoices>& outControl) noexcept;
    void advanceVoiceVcaJunctionEvent(
        Voice& voice, double dt, bool reconstructVca, bool isEvent,
        double previousTarget, double eventPosition, double target,
        double vcaThermal,
        VcaControlReconstruction& vcaInterval) noexcept;
    [[nodiscard]] float subLevelCurrent(bool enableDiode) const noexcept;
    void prepareVoiceFilterInto(
        Voice& voice, const EngineParameters& parameters,
        float noiseSample, VoiceFilterFrame& frame) noexcept;
    [[nodiscard]] float applyVoiceFilterShotNoise(
        Voice& voice, const VoiceFilterFrame& frame, float filtered,
        const VoiceFilterIslandContext* context = nullptr) noexcept;
    [[nodiscard]] bool voiceFilterRateIslandEnabled() const noexcept;
    void refreshVoiceCardIslandCache(int cardIndex) noexcept;
    void populateVoiceFilterIslandContext(
        Voice& voice, const VoiceFilterFrame& frame,
        VoiceFilterIslandContext& context, bool preservePrehistory) noexcept;
    [[nodiscard]] VoiceFilterIslandContext prepareVoiceFilterIslandContext(
        Voice& voice, const VoiceFilterFrame& frame) noexcept;
    void resumeVoiceFilterIslandIfResting(Voice& voice, float input) noexcept;
    [[nodiscard]] float renderVoiceFilterIsland(Voice& voice, const VoiceFilterFrame& frame) noexcept;
    void resetVoiceFilterIsland(Voice& voice, bool warm) noexcept;
    void restVoiceFilterIsland(Voice& voice, const VoiceFilterFrame& frame) noexcept;
#if defined(YOUKNOW_HAS_VCF_PAIR_SIMD)
    [[nodiscard]] std::array<float, 2> renderVoiceFilterIslandPair(
        Voice& first, const VoiceFilterFrame& firstFrame,
        Voice& second, const VoiceFilterFrame& secondFrame) noexcept;
    [[nodiscard]] std::array<float, 4> renderVoiceFilterIslandQuad(
        const std::array<Voice*, 4>& voices,
        const std::array<const VoiceFilterFrame*, 4>& frames) noexcept;
    void restVoiceFilterIslandPair(
        Voice& first, const VoiceFilterFrame& firstFrame,
        Voice& second, const VoiceFilterFrame& secondFrame) noexcept;
    void restVoiceFilterIslandQuad(
        const std::array<Voice*, 4>& voices,
        const std::array<const VoiceFilterFrame*, 4>& frames) noexcept;
#endif
    [[nodiscard]] VoiceFilterFrame prepareVoiceFilter(
        Voice& voice, const EngineParameters& parameters,
        float noiseSample) noexcept;
    [[nodiscard]] float finishVoiceFilter(Voice& voice,
                                          float filtered) noexcept;
    template <bool useCubicEarly = false>
    float renderVoice(Voice& voice, const EngineParameters& parameters,
                      float noiseSample) noexcept;
#if defined(YOUKNOW_HAS_VCF_PAIR_SIMD)
    [[nodiscard]] std::array<float, 2> renderVoicePair(
        Voice& first, Voice& second, const EngineParameters& parameters,
        float noiseSample) noexcept;
    [[nodiscard]] std::array<float, 4> renderVoiceQuad(
        const std::array<Voice*, 4>& voices,
        const EngineParameters& parameters, float noiseSample) noexcept;
#endif
    // The cheap advance a retired physical card takes under the fast VCF
    // tanh modes: exactly the free-running state a reassignment can hear --
    // DCO PIT/ramp state, sub-divider level, per-cycle render scale, card noise,
    // plus the comparator's control-rate threshold/endpoint and C56/C50's slow
    // state -- with none of the reconstruction or filter work whose output is
    // discarded behind the shut VCA. See Voice::freewheeling.
    void freewheelVoiceCard(Voice& voice) noexcept;
    void advanceLfo(const EngineParameters& parameters) noexcept;
    void sampleSyncedLfo() noexcept;
    void sampleSyncedLfoDelay() noexcept;
    void advanceLfoDelay(const EngineParameters& parameters) noexcept;
    void updateVoiceCardDrift(VoiceCard& card) noexcept;
    // The factor the engine would actually run for a requested rung at the
    // current host rate: the request, sanitised, capped by the deepest rung
    // that rate still needs to reach the bandlimiting target.
    [[nodiscard]] int effectiveOversampleFactor(int requestedFactor) const noexcept;
    void updateProcessingRate(bool preserveFreeRunningState = false) noexcept;
    void refreshLatencyPad() noexcept;
    [[nodiscard]] double runningLatencySamples(int factor) const noexcept;
    [[nodiscard]] double runningLatencySamples(int factor,
        CircuitRate rate) const noexcept;
    [[nodiscard]] double maximumLatencySamples() const noexcept;
    void rebuildRateDependentVoiceState() noexcept;
    bool applyPendingOversamplingIfIdle() noexcept;
    // Padding that keeps the reported latency constant. Reporting a different
    // figure when the quality setting changes would make the host renegotiate
    // its compensation mid-transport, so the shallower configurations are
    // padded out to the deepest one's group delay instead.
    void applyLatencyPad(float& left, float& right) noexcept;
    [[nodiscard]] OutputSummerAntialias::Context outputSummerHostNoiseContext() noexcept;
    [[nodiscard]] ChorusRateIsland::Controls chorusRateControls(
        const EngineParameters& parameters) const noexcept;
    void processOutputSummer(float& left, float& right,
                             const EngineParameters& parameters,
                             const OutputSummerAntialias::Context* islandContext = nullptr) noexcept;
    // Group delay of the whole chain for an oversampling factor, in output
    // samples: the bandlimiting tracks' own delay, which runs at the internal
    // rate, plus each decimation stage's.
    [[nodiscard]] static double totalLatencySamples(int factor) noexcept;
    void downsamplePair(HalfbandDecimator& decimator,
                        float firstLeft, float firstRight,
                        float secondLeft, float secondRight,
                        float& outputLeft, float& outputRight) noexcept;
    void updateActiveVoiceCount() noexcept;
    void updateOriginalUnisonCardGains(bool prime) noexcept;
    [[nodiscard]] int voiceLimit() const noexcept;

    // What the panel is set to. Discrete settings -- key mode, voice count,
    // waveform switches, chorus mode -- take effect the moment they are
    // written, because the switches they model are switches.
    EngineParameters targetParameters_ {};
    EngineParameters activeParameters_ {};
    // Volume is the one continuous control wired straight into the audio
    // path -- a true potentiometer, not a patch parameter -- so it is glided
    // per sample. Every other continuous control on the panel is digitised
    // to seven bits and delivered through the converter scan, exactly as the
    // patch memory implies: a control that can be saved and recalled cannot
    // be a pot in the signal path.
    static constexpr float panelGlideSeconds = 0.005f;
    float glidedVolume_ { 0.8f };
    float unisonOutputGain_ { 1.0f };
    float unisonOutputTarget_ { 1.0f };
    float unisonOutputStep_ { 0.0f };
    int unisonOutputSamplesRemaining_ { 0 };
    // A host voice-count extension at the individual card outputs, ahead of
    // the shared HPF/VCA/chorus. All six physical cards and both firmware CPUs
    // continue running; this must never alter their gates, DACs or histories.
    static constexpr double originalUnisonCardTransitionSeconds = 0.005;
    std::array<float, hardwareVoices> originalUnisonCardGain_ {};
    std::array<float, hardwareVoices> originalUnisonCardTarget_ {};
    std::array<float, hardwareVoices> originalUnisonCardStep_ {};
    std::array<int, hardwareVoices> originalUnisonCardSamplesRemaining_ {};
    // On leaving reduced Unison, do not resurrect the hidden old stack's
    // releases. A card rejoins Poly when idle or at its next firmware gate-on.
    unsigned originalUnisonSuppressedCards_ { 0 };
    // Digital trim shares the 5 ms host-rate glide but never enters the
    // volume potentiometer or either physical output route. Double precision
    // lets the final float gain settle to its exact target, including unity.
    double glidedOutputTrimGain_ { 1.0 };
    // A glide needs somewhere to start. The first valid, positive-length
    // render after a reset takes the panel as it stands rather than sliding up
    // to it, or a startup snapshot would fade in when the transport rolled.
    // That same one-shot boundary owns startup hold priming: repeated snapshots
    // may replace the reset image until this flag is set, but later silence or
    // panic must not turn an ordinary panel edit into a direct converter write.
    // The historic name is retained because executable-local audit probes read
    // this private state as the Volume glide's first-render marker.
    bool panelGlidePrimed_ { false };
    // Resolved when a sanitized snapshot is accepted. It occupies existing
    // padding before sampleRate_, leaving all later member offsets unchanged.
    bool useCubicEarly_ { false };
    double sampleRate_ { 48000.0 };
    float inverseSampleRate_ { 1.0f / 48000.0f };
    double oversampledRate_ { 192000.0 };
    float inverseOversampledRate_ { 1.0f / 192000.0f };
    ProcessingCoefficients processingCoefficients_ {};
    // Holds both discrete noise sources' power density constant with rate, so a
    // quality change does not move the level a listener hears. It deliberately
    // does NOT equalise their total power: a shallower grid carries less
    // bandwidth, and the shaped rail's total RMS is therefore ~0.9 dB lower at
    // 1x than at 4x. Nearly all of that sits above 8 kHz -- the 20 Hz-2 kHz
    // band holds to within 0.5 dB, which is what
    // testMainNoiseDensityIsProcessingRateInvariant guards. Equalising total
    // power instead was tried and rejected: it buys the inaudible top octave
    // back by pushing the audible band 0.65 dB the wrong way.
    float noiseRateScale_ { 1.0f };
    int oversampling_ { 4 };
    // Applied and requested rungs of the quality ladder, as factors. They differ
    // only while a deferred change waits for the instrument to fall idle.
    int oversamplingApplied_ { maximumOversampleFactor };
    int oversamplingRequested_ { maximumOversampleFactor };
    CircuitRate circuitRateApplied_ { CircuitRate::Max };
    CircuitRate circuitRateRequested_ { CircuitRate::Max };
    // How long the voices have been silent, and how long the output path needs
    // to run dry once they are: the delay lines' longest setting plus the
    // decimation and filter stages' group delay.
    static constexpr double outputPathQuietSeconds = 0.04;
    int oversamplingIdleSamples_ { 0 };
    int oversamplingQuietSamples_ { 1 };
    // A processing-rate change has to rebuild rate-dependent filters and BBD
    // lines. A short output fade brackets that reset even when the path only
    // carries an unobservable tail; this keeps the transition independent of
    // host block size and of a simultaneous Chorus switch. A newly sounding
    // voice reverses a pending fade instead of being muted to finish a quality
    // change. The host-rate output capacitors are deliberately not rebuilt.
    enum class RateTransition { Idle, FadingOut, FadingIn };
    static constexpr double rateTransitionSeconds = 0.005;
    RateTransition rateTransition_ { RateTransition::Idle };
    float rateTransitionGain_ { 1.0f };
    float rateTransitionStep_ { 1.0f };
    double dcoReferenceClockRatio_ { 1.0 };
    bool dcoResetCircuitEnabled_ { false };
    DcoResetCircuit::Calibration dcoResetCalibration_ {};
    double dcoMasterClockRatio_ { 1.0 };
    bool dcoTemperatureProxyEnabled_ { false };
    double dcoTemperatureReferenceFactor_ { 1.0 };
    float dcoClockTemperatureCelsius_ { -1000.0f };
    void refreshDcoMasterClock() noexcept;
    [[nodiscard]] double actualRangeClockHz(DcoRange range) const noexcept
    {
        return rangeClockHz(range) * dcoMasterClockRatio_;
    }
    // IC35 terminal carry makes TP5 fall, and every M82C53 counts on that
    // falling edge. One raw master-clock tick later IC35 synchronously reloads; TP5
    // then rises after propagation. Keep those phases separate so PIT /WR
    // ties are compared with the former and PF RANGE writes with the latter.
    // Both countdowns use periods of the currently requested range clock and
    // can exceed one while an old-modulus cycle completes.
    double rangeClockClocksToFallingEdge_ { 1.0 };
    double rangeClockClocksToReload_ { 0.0 };
    bool rangeClockTransitionPending_ { false };
    // Fractional pass scheduler. Keeping phase in passes avoids truncating
    // 4.2 ms to a whole internal-sample count at arbitrary host rates.
    double controlScanPhase_ { 1.0 };
    // The B-2 and service chart establish order and that writes are sequential,
    // not exact physical offsets. The default normalized profile prevents the
    // six DCOs from being falsely reset on one sample; a measured profile can
    // replace it without changing destination ownership or queue order.
    ConverterTimingProfile converterTimingProfile_ {
        ConverterTimingProfile::NormalizedServiceChart };
    ConverterTimingProfile activeConverterTimingProfile_ {
        ConverterTimingProfile::NormalizedServiceChart };
    std::array<double, converterWritesPerPass> converterEventPhases_ {};
    std::size_t nextConverterWrite_ { 0 };
    double converterPassEndPhase_ { 1.0 };
    std::array<double, converterWritesPerPass> converterInhibitPhases_ {};
    bool voiceBoardCommandReplayRequested_ { false };
    bool voiceBoardCommandReplayActive_ { false };
    FirmwareControlTrace::State firmwareControlState_ {};
    FirmwareControlTrace::Result firmwareControlTrace_ {};
    std::array<std::uint16_t, converterWritesPerPass> firmwareConverterCodes_ {};
    std::uint8_t firmwarePassResetMask_ { 0 };
    // Host master tune beyond the panel's signed byte, held for the pass with
    // the RAM snapshot and added to the firmware's pitch word.
    std::int16_t firmwareTuneExtension_ { 0 };
    std::size_t nextFirmwareControlEvent_ { 0 };
    bool firmwareControlTraceValid_ { true };

    // PWM has its own exact FF4F-derived DAC code, computed beside the
    // late-loop LFO update and held until the next PWM converter write so a
    // host edit cannot splice two firmware passes together. The DCO and VCF
    // LFO words below are likewise held for the pass.
    std::uint16_t converterPassPwmDacCode_ { 0x0fffu };
    // Physical envelopes belong to the later VCF/VCA train, not the DCO
    // transaction. Fractional PWM/VCA peeks and polls share one update.
    std::array<bool, hardwareVoices> converterPassEnvelopeUpdated_ {};
    // All six glide RAM words are stored before the shared SUB write.
    bool converterPassPortamentoUpdated_ { false };
    // PhaseZeroDiagnostic has to bootstrap its next pass before PIT prep.
    bool converterNextPassPortamentoUpdated_ { false };
    PassiveHoldEventLatch passiveHoldEventLatch_ {};
    bool envelopeHoldsConfigured_ { false };
    std::array<EnvelopeHoldCircuit::Configuration, hardwareVoices> envelopeHoldConfiguration_ {};
    std::array<EnvelopeHoldCircuit, hardwareVoices> envelopeHolds_ {};
    VcfHoldInterval resonanceVcfHoldInterval_ {};
    std::array<VcfHoldInterval, maxVoices> cutoffVcfHoldIntervals_ {};
    std::array<bool, maxVoices> exactVcfControlInterval_ {};
    // Precomputed 10^(aging * drift / 20) so the per-sample noise mix never
    // pays a pow; exactly 1 at aging zero.
    float agedNoiseGain_ { 1.0f };
    bool assignmentRescanPending_ { false };
    bool assignmentRescanPassArmed_ { false };
    // A mutable plug-in voice count has no hardware equivalent. If a Unison
    // stack is widened during a rescan, newly admitted slots adopt the old
    // stack's glide position rather than joining from unrelated CPU history.
    std::array<bool, maxVoices> rescanPreviousUnisonMembers_ {};
    bool rescanUnisonMidiValid_ { false };
    float rescanUnisonMidi_ { 60.0f };
    bool prepared_ { false };
    bool anyVoiceActive_ { false };
    // Set only inside processHoldingIdleCards(): inactive cards are skipped.
    bool holdIdleCards_ { false };
    int activeVoiceCount_ { 0 };
    std::uint64_t generation_ { 0 };

    // One shared free-running modulator, exactly as the hardware has. Because
    // it is shared, six voices vibrato together rather than smearing. It is
    // not a phase accumulator: the supplied hash-matched B-2 code adds a
    // rate coefficient to a
    // clamped integer accumulator and flips direction on the clamp, and a
    // polarity bit halves that into a bipolar triangle. The clamp discards
    // whatever the last step overshot by, which quantises fast settings onto
    // a coarse grid of rates. The mechanism is kept separate from the still-
    // recovered coefficient law documented in OQ-13.
    std::uint16_t lfoAccumulator_ { 0u }; // 0..0x1fff
    double lfoSyncPhase_ { 0.0 }; // cycles; independent of converter scan timing
    double lfoSyncDelayProgress_ { 0.0 }; // 0..1 hold, 1..2 fade; tempo-independent progress
    bool lfoRising_ { true };
    float lfoPolarity_ { 1.0f };
    float lfoValue_ { 0.0f };
    float lfoDelayLevel_ { 0.0f };
    std::uint8_t lfoDelayByte_ { 0u };
    // The hardware modulator, delay envelope and note generators advance on
    // the converter scan. Sync clocks use fractional time but retain that
    // same sampled modulation staircase.
    std::uint32_t lfoDelayHoldoff_ { 0u }; // 0..0x4000
    std::uint32_t lfoDelayFade_ { 0u };    // 0..0x10000
    // The resonance control voltage: one converter output shared by every
    // voice's regeneration amplifier, quantised to the panel byte and slewed
    // on its own hold capacitor like the rest of the scanned points.
    float resonanceCvTarget_ { 0.0f };
    float resonanceCv_ { 0.0f };

    // The service timing chart routes exactly one hold each to PWM, sub level
    // and noise level. Every voice card consumes these shared voltages, while
    // its downstream comparator and level errors remain card-specific.
    // The PWM hold crosses two smoothing poles on its way to the comparators
    // -- IC17a's R118+VR31/C62 feedback, then R119/C63 -- so it carries the
    // opamp output as a second continuous state between the target and the
    // value the cards see.
    float pwmVoltsTarget_ { 6.0f };
    double pwmVoltsFirstPole_ { 6.0 };
    double pwmVolts_ { 6.0 };
    float subCvTarget_ { 0.0f };
    double subCv_ { 0.0 };
    float noiseCvTarget_ { 0.0f };
    float noiseCv_ { 0.0f };

    // One noise generator serves every voice, so noise sums coherently as more
    // keys are held instead of staying at a fixed level. Its own support
    // circuit band-shapes it before the NOISE rail: C42 into the BA662's
    // 4.7 kOhm input bias makes a 33.9 Hz high-pass ahead of the level OTA,
    // and C41 against R79 loads the OTA's output with a 4.82 kHz pole. Both
    // run at the internal rate; their states are physical node voltages, so
    // they survive a quality change like the coupling capacitors do.
    protocodus::dsp::math::Random noiseRandom_ { 0x6d2b79f5u };
    HighPass noiseSourceHighPass_;
    HighPass noiseSourceLowPass_;
    NoiseC41LowPass noiseSourceMagnitude_;
    VoiceVcaAntialias::Kernel voiceVcaAntialiasKernel_ {};
    VoiceVcaAntialias::Kernel chorusRateIslandKernel_ {};
    // IC6's own FIR outside the shared chorus island. It keeps the full
    // factorForRate law whatever the voice circuit rate selects.
    VoiceVcaAntialias::Kernel outputSummerAntialiasKernel_ {};
    float noiseSourceHighPassG_ { 0.01f };
    float noiseSourceLowPassG_ { 0.1f };

    // The lever is read by the converter, not wired to the voices: its value
    // is sampled once per scan pass, reduced to the assigner's signed command
    // and formed into the DCO and VCF words there, and whatever smoothing the
    // player hears is the hold capacitors' own. A fast flick therefore steps
    // at the scan rate, as the hardware's does.
    float pitchBendTarget_ { 0.0f };
    std::int32_t dcoPitchBendWord_ { 0 };
    std::int32_t vcfBendCountsWord_ { 0 };
    std::int32_t dcoLfoPitchWord_ { 0 };
    std::int32_t vcfLfoCountsWord_ { 0 };
    float modWheelTarget_ { 0.0f };
    float channelAftertouchTarget_ { 0.0f };
    float channelAftertouch_ { 0.0f };
    bool sustainPedalDown_ { false };
    // Original's host request can lead the serially delivered B-2 HOLD bit.
    // Never deduplicate a new gesture against that delayed hardware mirror.
    bool originalSustainPedalTarget_ { false };

    float outputSlewStateLeft_ { 0.0f };
    float outputSlewStateRight_ { 0.0f };
    float outputBandwidthStateLeft_ { 0.0f };
    float outputBandwidthStateRight_ { 0.0f };
    // Actual input/output difference histories, not capacitor voltages.
    // Retain them on live quality changes; hard reset clears both channels.
    OutputJackLowPass outputSummerMagnitudeLeft_ {};
    OutputJackLowPass outputSummerMagnitudeRight_ {};
    OutputSummerAntialias outputSummerAntialias_ {};
    ChorusRateIsland chorusRateIsland_ {};
    OutputSummerAntialias::Context outputSummerDelayedContext_ {};
    std::array<OutputSummerAntialias::Context, latencyPadRingSize> outputSummerHostContexts_ {};
    int outputSummerHostContextWrite_ {};
    protocodus::dsp::math::Random outputNoiseRandomLeft_ { 0x91e10da5u };
    protocodus::dsp::math::Random outputNoiseRandomRight_ { 0xd1b54a35u };
    protocodus::dsp::math::Random outputWiperNoiseRandomLeft_ { 0x94d049bbu };
    protocodus::dsp::math::Random outputWiperNoiseRandomRight_ { 0x8538ecadu };
    protocodus::dsp::math::Random headphoneNoiseRandomLeft_ { 0x7c159e37u };
    protocodus::dsp::math::Random headphoneNoiseRandomRight_ { 0xe1a6b82du };
    protocodus::dsp::math::Random headphoneOutputNoiseRandomLeft_ { 0x3b71c92du };
    protocodus::dsp::math::Random headphoneOutputNoiseRandomRight_ { 0x8d4e6a13u };
    protocodus::dsp::math::Random headphoneIntrinsicNoiseRandomLeft_ { 0x91ac6e27u };
    protocodus::dsp::math::Random headphoneIntrinsicNoiseRandomRight_ { 0x2e735bd1u };
    protocodus::dsp::math::Random commonVcaNoiseRandom_ { 0x7f4a7c15u };
    OtaShotNoise::Random commonVcaControlRandom_ {protocodus::dsp::math::Random(0x6412b9a7u)};
    CommonVcaControlNoise commonVcaControlNoise_ {};

    float displayEnvelope_ { 0.0f };
    float displayLfo_ { 0.0f };
    int displayVoiceMask_ { 0 };

    std::array<float, 128> heldNoteVelocities_ {};
    std::array<std::uint16_t, 128> heldNoteCounts_ {};
    // Distinct first presses, oldest first. Bounded keyboard storage avoids
    // allocation and timestamp wrap; duplicate Note Ons never change order.
    std::array<std::uint8_t, 128> heldNoteOrder_ {};
    int heldNoteOrderSize_ { 0 };
    bool singleVoiceLastNotePriority_ { false };
    bool physicalVoicePowerOnGlide_ { false };
    float filterSourceBalance_ { 1.0f };
    float productOutputGain_ { 1.0f };

    std::array<Voice, maxVoices> voices_ {};
    std::array<VoiceCard, maxVoices> cards_ {};
    HalfbandDecimator firstDecimator_ {};
    HalfbandDecimator secondDecimator_ {};
    std::array<float, halfbandTaps> halfbandKernel_ {};
    protocodus::dsp::filters::DelayLine<float, latencyPadRingSize> latencyPadLeft_ {};
    protocodus::dsp::filters::DelayLine<float, latencyPadRingSize> latencyPadRight_ {};
    int latencyPadSamples_ { 0 };

    int driftControlCountdown_ { 0 };

    Chorus chorus_ {};

    // C14/R39 AC-couple the summed voices before the switched high-pass. Both
    // networks occur once on the jack board rather than once per voice, which
    // is why they live here and carry no per-voice dispersion.
    HighPass voiceBusCoupling_ {};
    HighPassSwitchCircuit highPassSwitch_ {};
    double highPassSwitchResistance_ { 0.0 };
    float voiceBusCouplingG_ { 0.0001f };
    // Shared by all six cards: one part number, one nominal corner. The state
    // is per voice because each card has its own capacitor.
    float moduleCouplingG_ { 0.0001f };
    // C59/VR27, between each card's filter output and its own amplifier. Same
    // arrangement as the module input above: one nominal corner, one state per
    // voice, because each card carries its own capacitor.
    float vcaInputCouplingG_ { 0.0001f };
    HighPass highPass_ {};
    float highPassG_ { 0.01f };
    float highPassShelf_ { 1.0f };
    float highPassHigh_ { 1.0f };
    // R23/C11 (Three) and R21/C10 (Two) each hold their own charge. While a
    // leg is selected its state is driven by the coupled bus at that leg's own
    // passband corner -- highPassG_ already is that corner -- so its state is
    // exactly the capacitor voltage. While it is not, it is fed silence at its
    // own much slower undriven corner, and its residual current still reaches
    // the summing node through its 47 kOhm.
    HighPass highPassTwoLeg_ {};
    HighPass highPassThreeLeg_ {};
    float highPassTwoDepartG_ { 0.001f };
    float highPassThreeDepartG_ { 0.001f };
    // The Boost leg (IC3 Y3), jack board p. 15, as its three real charge
    // stores rather than the collapsed shelf: Y3 -> (C9 47 nF || R22 47 kOhm)
    // -> node N, C8 10 nF to ground, R20 into IC4b(+); IC4b is non-inverting
    // with R18 100 kOhm (C6 22 nF across it) over R19 10 kOhm, so x11 at DC
    // and x1 above C6's corner; its output reaches IC4a's summing node
    // through R24 220 kOhm and Y3 itself through R25 47 kOhm, against R29
    // 47 kOhm feedback. While selected, Y3 is the coupled bus. Deselected,
    // Y3 hangs on R25 to the virtual earth and C8 discharges back through
    // R22||C9 and R25 into that node -- the departing tail -- while IC4b keeps
    // amplifying whatever N holds. Re-selection puts the bus step across C9
    // in series with C8, so N jumps by C9/(C8+C9) of it.
    struct BoostBranch
    {
        double vN { 0.0 };    // across C8, node N to ground
        double vC9 { 0.0 };   // across C9, Y3 side positive
        double vC6 { 0.0 };   // across C6, IC4b output side positive
        // Bilinear integrator states behind the driven link pole and C6.
        double linkState { 0.0 };
        double c6State { 0.0 };
        bool selected { false };
        void reset() noexcept;
    };
    struct BoostBranchCoefficients
    {
        double linkG { 0.0 };   // TPT g of the R22 (C8 + C9) pole
        double c6G { 0.0 };     // TPT g of the R18 C6 pole
        // Trapezoidal one-step map of [vN, vC9] with Y3 undriven.
        double m00 { 1.0 }, m01 { 0.0 }, m10 { 0.0 }, m11 { 1.0 };
    };
    BoostBranch boostBranch_ {};
    BoostBranchCoefficients boostBranchCoefficients_ {};
    void updateBoostBranchCoefficients() noexcept;
    [[nodiscard]] float processBoostBranch(float coupled,
                                           bool selected) noexcept
    {
        return processBoostBranch(boostBranch_, coupled, selected);
    }
    [[nodiscard]] float processBoostBranch(BoostBranch& branch, float coupled,
                                           bool selected) noexcept;
    [[nodiscard]] float stepHighPassBus(HighPass& coupling, HighPass& shared,
                                        HighPass& twoLeg, HighPass& threeLeg,
                                        BoostBranch& boost, float busInput,
                                        const EngineParameters& parameters) noexcept;

    // Differential stereo bus state for optional Unison Stereo Spread; remains
    // completely idle whenever unisonSpread == 0 or keyMode != Unison.
    HighPass sideVoiceBusCoupling_ {};
    HighPassSwitchCircuit sideHighPassSwitch_ {};
    HighPass sideHighPass_ {};
    HighPass sideHighPassTwoLeg_ {};
    HighPass sideHighPassThreeLeg_ {};
    BoostBranch sideBoostBranch_ {};
    HighPass sideCommonVcaInputCoupling_ {};
    OutputJackLowPass sideCommonVcaOutputPole_ {};
    bool unisonSpreadPathActive_ { false };
    float glidedUnisonSpread_ { 0.0f };
    float glidedAftertouchVca_ { 0.0f };

    // C12/R36 immediately before the shared uPC1252H2 VCA.
    HighPass commonVcaInputCoupling_ {};
    float commonVcaInputCouplingG_ { 0.0001f };
    // IC2b's common output, upstream of both dry and wet paths. These are
    // numerical signal histories; clear them under the live HQ safety fade.
    OutputJackLowPass commonVcaOutputPole_ {};

    // One independent C17/C20 charge state per IC6 output. Its coefficient and
    // observed gain follow the glided pot position and fixed internal wiper
    // load, but the capacitor itself stays continuous when Volume moves.
    HighPass outputCouplingLeft_ {};
    HighPass outputCouplingRight_ {};
    float outputCouplingG_ { 0.0001f };
    // Magnitude-matched C22/C21 pole after coupling and wiper noise, at the
    // host rate. Recompute the coefficients as VOLUME changes the source
    // resistance; retain signal histories (not a claimed capacitor voltage).
    OutputJackLowPass outputJackLeft_ {};
    OutputJackLowPass outputJackRight_ {};
    OutputJackLowPass::Coefficients outputJackCoefficients_ {};
    OutputNetwork outputNetwork_ {};
    HeadphoneOutput headphoneOutput_ {};

    // VCA LEVEL controls the single jack-board VCA after the six voice cards
    // and shared HPF. It is not part of each voice's envelope VCA.
    float sharedVcaTarget_ { 0.0f };
    double sharedVca_ { 0.0 };

    // Deterministic physical circuit state: voice card thermal warmup timer (s)
    // and power supply rail droop (V) under heavy polyphonic loading.
    //
    // Double precision, for the same reason `HighPass::state` is: the timer is
    // advanced once per *internal* sample, so its increment is 5.208e-6 s at a
    // 192 kHz internal rate. A float total passing 128 s carries a 1.526e-5 s
    // ULP -- three times that increment -- and every further addition rounds
    // away, freezing the clock at 128.0 s and the modelled chassis at 26.99 C
    // for the rest of the session. Which power-of-two boundary caught it
    // depended on the internal rate, so the quality switch moved the modelled
    // physics: at a 48 kHz internal rate the freeze was at 512.0 s and
    // 31.51 C, which is exactly what `voiceEnergyFollowerSeconds` above
    // forbids for the same reason. In double the increment stays
    // eight orders of magnitude above half an ULP. Keep this precision even
    // with the accelerated 3 s startup, so session age still advances.
    double thermalWarmupSeconds_ { 0.0 };
    bool thermalStartsSettled_ { false };
    // 1 - (1-w0)*exp(-t/tau), where w0 is 1 for an explicitly settled start.
    // Advanced once per internal sample beside the timer
    // above. It is chassis-wide, so recomputing it per voice recomputed the
    // same number six times.
    float thermalWarmupFraction_ { 0.0f };
    double thermalWarmupStepDecay_ { 1.0 };
    double thermalWarmupDecay_ { 1.0 };
    int thermalWarmupResyncCounter_ { 0 };
    float powerSupplyDroop_ { 0.0f };
    // The rail ripple's phase and the volts it puts on the card rail this
    // internal sample (see advanceRailRipple). Double for the phase, so an
    // accumulated 2 pi never rounds the increment away.
    double railRipplePhase_ { 0.0 };
    double railRipplePhaseStep_ { 0.0 };
    double railRippleCosStep_ { 1.0 };
    double railRippleSinStep_ { 0.0 };
    double railRippleCos_ { 1.0 };
    double railRippleSin_ { 0.0 };
    int railRippleResyncCounter_ { 0 };
    float railRippleVolts_ { 0.0f };
    float railRipplePeakVolts_ { railRipplePeakVolts() };
    mutable double cachedSubCv_ { -1.0 };
    mutable float cachedSubCurrent_ { 0.0f };
    mutable bool cachedSubDiode_ { false };
    mutable bool cachedSubCurrentValid_ { false };
    // Settled once per block beside the converter hold coefficients, because
    // it depends on the internal rate the pending quality switch may just have
    // changed.
    float voiceEnergyFollower_ { 0.0f };
    float voiceIslandEnergyFollower_ {}, voiceIslandNoiseRateScale_ { 1.0f };
    // Each island phase samples the context's seven-node control arrays at
    // fixed positions, so their bracketing node, fraction and position are
    // prepared with the kernel rather than searched and divided per interval.
    struct VoiceIslandNode
    {
        std::size_t right { 1 };
        double fraction {}, position {};
    };
    std::array<std::array<VoiceIslandNode, OtaCascade::controlNodePositions.size()>,
               VoiceVcaAntialias::maximumFactor> voiceIslandNodes_ {};

    // The envelope generator is the one shared digital processor: ATTACK,
    // DECAY and RELEASE resolve to the same increment/multiplier for every
    // voice (see the note in updateVoiceEnvelope), so recomputing
    // them from the panel position on every voice's envelope update recomputed
    // the same three answers as many times as there are sounding cards. The
    // panel position is compared for exact equality, so this memo cannot
    // return anything the piecewise law would not have recomputed; sentinels
    // outside the control's 0..1 travel force the first solve.
    float envelopeLawAttack_ { -1.0f };
    float envelopeLawDecay_ { -1.0f };
    float envelopeLawRelease_ { -1.0f };
    std::uint16_t envelopeLawAttackIncrement_ { 0 };
    std::uint16_t envelopeLawDecayMultiplier_ { 0 };
    std::uint16_t envelopeLawReleaseMultiplier_ { 0 };

    // The glide law is the same shared-processor story: glideStepPerScan()
    // resolves PORTAMENTO's panel position through one eight-bit ADC lookup
    // that is identical for every voice, but both initialiseVoice() and
    // updateVoicePortamento() called it fresh on every voice's note-on
    // and glide update. resolveGlideStepPerScan() memoizes it the same way the
    // envelopeLaw* cache above memoizes ATTACK/DECAY/RELEASE: comparison is
    // exact equality against the same parameters.portamento source, so the
    // memo can never return anything the unconditional call would not have.
    CoupledSubMixer::Calibration coupledMixerCalibration_ {};
    CoupledSubMixer::PreparedCoefficients coupledMixerCoefficients_ {};
    bool coupledMixerEnabled_ { false };
    // Zero selects the existing voiced resistance; no preset selects an
    // override. Keeping this separate also detects incompatible calibration.
    double moduleInputCouplingResistanceOverrideOhms_ { 0.0 };
    bool serviceDerivedVcaCoupling_ { false };
    bool minimumInternalRate_ { false };
    float oscillatorLevelScale_ { 1.0f };
    float pulseLevelScale_ { 1.0f };

    float glideLawPortamento_ { -1.0f };
    float glideLawStepPerScan_ { 0.0f };
    struct SerialDcoEvent {
        enum class Kind { Control, Lsb, Msb, PitchCv, Range } kind;
        double position;
        unsigned value;
    };
    struct SerialHoldEvent {
        bool active=false;
        ConverterWrite write {ConverterDestination::Resonance, -1};
        double position=0.0;
        float previousTarget=0.0f, target=0.0f;
    };
    FirmwareSerialReplayConfiguration firmwareSerialConfiguration_ {};
    FirmwareSerialTrace::State firmwareSerialState_ {};
    FirmwareSerialTrace::Events firmwareSerialEvents_ {};
    FirmwareSerialTrace::Status firmwareSerialStatus_ {FirmwareSerialTrace::Status::ReachedTarget};
    FirmwareControlTrace::Tables firmwareSerialTables_ {};
    FirmwareSerialTrace::Tables firmwareSerialParameterTables_ {};
    // CPU bus latches are distinct from the caller's static panel. The HPF,
    // saw route and chorus consume IC40 at the containing audio endpoint;
    // this preserves their existing numerical grid, with at most one interval
    // of timing uncertainty, not a fractional switch-circuit solve.
    EngineParameters firmwareSerialCircuitParameters_ {};
    unsigned firmwareSerialIc40_ = 0;
    std::uint64_t firmwareSerialIc40States_ = 0;
    DcoRange firmwareSerialRange_ {DcoRange::Eight};
    DcoRange firmwareSerialIntervalStartRange_ {DcoRange::Eight};
    DcoRange firmwareSerialWalkRange_ {DcoRange::Eight};
    struct SerialRangeClock {
        double falling = 1.0, reload = 0.0;
        bool pending = false;
    };
    SerialRangeClock firmwareSerialClockStart_ {}, firmwareSerialClockEnd_ {};
    bool firmwareSerialRangeChanged_ = false;
    [[nodiscard]] DcoRange dcoCircuitRange() const noexcept;
    [[nodiscard]] const EngineParameters& circuitParameters() const noexcept;
    [[nodiscard]] double serialRangeClockPhase(const SerialRangeClock&, double,
                                              DcoRange) const noexcept;
    void advanceSerialRangeClock(SerialRangeClock&, double, DcoRange) const noexcept;
    void changeSerialRangeClock(SerialRangeClock&, DcoRange, DcoRange) const noexcept;
    void applySerialVoiceRange(Voice&, DcoRange, DcoRange, double, double,
                              double, bool) noexcept;
    void commitFirmwareSerialClock() noexcept;
    void applyFirmwareSerialIc40(unsigned, std::uint64_t) noexcept;
    std::size_t firmwareSerialScheduleCursor_=0;
    std::array<FirmwareSerialTrace::ByteReady, firmwareSerialStreamingCapacity>
        firmwareSerialStream_ {};
    std::size_t firmwareSerialStreamHead_=0, firmwareSerialStreamCount_=0;
    OriginalPerformance originalPerformance_ {};
    std::array<int,128> originalWireNotes_ {};
    std::array<float,128> originalNoteVelocities_ {};
    unsigned originalUnisonSyncPending_ { 0 };
    unsigned originalUnisonSyncBurstMask_ { 0 };
    bool originalPerformanceEnabled_ = false, originalPerformanceRendering_ = false;
    bool originalPerformanceHealthy_ = true;
    ConverterTimingProfile originalPerformancePreviousProfile_ = ConverterTimingProfile::NormalizedServiceChart;
    double firmwareSerialAudioStates_=0.0;
    long double firmwareSerialTimelineStates_=0.0L, firmwareSerialRateBaseStates_=0.0L;
    double firmwareSerialTimelineRate_=0.0;
    std::uint64_t firmwareSerialRateSamples_=0;
    // At most12 external stores (minimum11states apart) plus one pitch DAC
    // fit the125-state internal interval; an additional PF event still fits16.
    std::array<std::array<SerialDcoEvent,16>,hardwareVoices> firmwareSerialDcoEvents_ {};
    std::array<unsigned,hardwareVoices> firmwareSerialDcoCounts_ {};
    std::array<unsigned,hardwareVoices> firmwareSerialPitLsb_ {};
    std::array<bool,hardwareVoices> firmwareSerialPitNeedsMsb_ {};
    SerialHoldEvent firmwareSerialHoldEvent_ {};
    // While host LFO sync drives the replay, B-2's own LFO rate and delay
    // increments are held at zero; these keep its values for when sync ends.
    std::uint16_t firmwareSerialLfoRate_ = 0;
    std::array<std::uint16_t, 2> firmwareSerialLfoDelayIncrements_ {};
    bool firmwareSerialLfoRateHeld_ = false, firmwareSerialLfoDelayHeld_ = false;
    void initialiseFirmwareSerialReplay() noexcept;
    void advanceFirmwareSerialInterval(double seconds) noexcept;
    void applyFirmwareSerialLfoSync() noexcept;
    void applyFirmwareSerialRamEvent(const FirmwareSerialTrace::Event&) noexcept;
    [[nodiscard]] bool decodeFirmwareSerialDac(unsigned pa, ConverterWrite&) const noexcept;
    [[nodiscard]] float firmwareSerialDacTarget(const ConverterWrite&,unsigned code) const noexcept;
    [[nodiscard]] static unsigned scaleSerialPitchCvCode(unsigned code, std::int32_t atWord) noexcept;

};

} // namespace youknow
