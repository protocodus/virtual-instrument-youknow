# YouKnow — decision log

Model directions and listening verdicts. Choices made by ear and delegated
engineering choices are identified as such; neither turns an assumed parameter
into a measured value. Remaining calibration limits stay under
[known gaps](../README.md#known-gaps).

## 2026-12-14 — Vintage-default expressive & playability extensions (1.5.0)

Added eight host-automatable playability extensions (`Source/DSP/YouKnowEngine.h`,
`Source/DSP/YouKnowPanel.h`, `Source/PluginProcessor.cpp`,
`Tests/PublicParameterOrder.h`), expanding the public host parameter table from
55 to 63 parameters and adding MIDI Channel Pressure handling
(`setChannelAftertouch`, cleared on `reset()` and `allNotesOff()`, preserved
across `allSoundOff()`):

- **Aftertouch (`aftertouchVcf`, `aftertouchVca`, `aftertouchLfo`).** Routes
  MIDI Channel Pressure to filter cutoff, VCA output level, and DCO vibrato
  depth (0–100%, default `0%`).
- **Velocity (`velocityVcf`, `velocityPwm`).** Independent velocity-to-VCF and
  velocity-to-PWM sensitivity alongside the existing `velocity` (VCA) control
  (0–100%, default `0%`).
- **Unison (`unisonSync` / `Unison Phase`, `unisonSpread`).** `Unison Phase`
  selects `Free` (default, Juno-106 free-running stack) or `Sync` (re-aligning
  all active unison DCO ramps, sub-dividers, and pulse comparators on a fresh
  unison keydown without disturbing per-card trims). `Unison Spread` pans
  active unison cards symmetrically across the stereo bus via a differential
  side bus that stays completely idle at `0%` or outside Unison (0–100%,
  default `0%`).
- **Chorus (`chorusMono`).** Folds the stereo BBD wet return to mono while
  preserving dry summer leg behaviour (`Off` default).

**Vintage-default parity & active probe (`youknow_probe_1_5_0`, 48 kHz).**
When all new controls stay at their defaults (`0%` / `Free` / `Off`), both
polyphonic and Unison+Chorus renders remain bit-exact (`0.0` max absolute
difference even with Channel Pressure `127`, confirmed in
`YouKnow.Engine::testVintageDefaultPlayabilityExtensions` and
`metrics_1_5_0.json`). Under active verification: `aftertouchVcf=100%` lifts a
25%-cutoff Saw by `+42.19 dB` at pressure `127`; `aftertouchVca=100%` adds
`+6.02 dB` (`×2.0`); `aftertouchLfo=100%` adds `±3.88` semitones DCO
vibrato; `velocityVcf=100%` separates velocity `19` vs `127` by `+60.02 dB`;
`velocityPwm=100%` shifts pulse duty from `43.85%` (`vel=19`) to `8.40%`
(`vel=127`); `unisonSync` alters unison attack phase alignment after staggered
polyphonic play (`max_abs_diff = 0.015787`); `unisonSpread` widens stereo
`L−R / L+R` from `−33.93 dB` (`0%`) to `−10.64 dB` (`50%`) and `−4.65 dB`
(`100%`); and `chorusMono` folds `C3` Saw Chorus I `L−R / L+R` from `−0.08 dB`
to `−33.88 dB`. `YouKnow.ParameterReach` verifies all 63 parameters (`0`
failures).

## 2026-12-13 — CircuitRate::Max quiescent resting & paired SIMD islands (1.5.0)

Reduced CPU load without altering active audio or reported latency (`120`
samples at 48 kHz) (`7562f97`):

- **`CircuitRate::Max` quiescent voice resting.** `YouKnowEngine` now rests
  genuinely quiescent voice cards in `CircuitRate::Max`
  (`isVoiceFilterQuiescent` / `voiceIslandClosedRingThreshold`) once the card's
  VCA/envelope is idle, filter/coupler states fall below `1e-12`, and
  `VoiceVcaAntialias::zeroLocalOutputs` fills the local output ring, while
  preserving `enableCardJohnsonFloor` noise chronology.
- **Paired SIMD voice & chorus paths.** Added paired SIMD voice-filter island
  execution (`YOUKNOW_HAS_VCF_PAIR_SIMD` / `renderVoiceFilterIslandPair`),
  vectorized chorus Newton follower solving and exact support transitions
  (`Double2` in `YouKnowChorus.cpp`), and 4-lane symmetric FIR decimation in
  `ChorusRateIsland`.

**Verified CPU (`youknow_probe_1_5_0` vs `1.4.16` `metrics.json`, 48 kHz, Apple
M1 Max, 3-round median).** `warm_pad_ch2` (`Max`) fell from `438.92` to
`422.37 ms/s` (`Normal`: `286.96` → `284.49 ms/s`); `brass_lead_ch1` (`Max`)
from `431.42` to `406.16 ms/s` (`Normal`: `236.96` → `234.48 ms/s`); and
`sub_bass_boost` (`Max`, single-voice bass with rests) from `357.55` to
`308.89 ms/s` (`−13.6%`; `Normal`: `180.82` → `162.24 ms/s`, `−10.3%`). Probe
workloads measured `265.75 ms/s` (`1v_saw_dry` `Max`, `130.50` `Normal`),
`330.88 ms/s` (`6v_full_mixer_dry` `Max`, `226.53` `Normal`), `417.56 ms/s`
(`6v_full_mixer_chorus2` `Max`, `270.87` `Normal`), and `397.40 ms/s`
(`idle_chorus_I` `Max`, falling to `103.95 ms/s` under
`processHoldingIdleCards()` at `Max` and `58.56 ms/s` at `Normal`). On the
4× / `Exact` tanh / `MersonHalfSteps` preset-demo suite (`build-dsp/cpu.json`),
all 8 demos and 8 stress runs pass `YouKnow.CpuBudget` at `1.0113×–1.2413×`
realtime (median `1.0673×`).

## 2026-12-13 — Balanced LowerRoot coupled-mixer prior default (OQ-15, 1.5.0)

Returned the product's coupled `WAVE`/`SUB`/`D6`/`C56` mixer default from
`CoupledSubMixer::SourcePrior::UpperRoot` (`~95.66 kΩ`, adopted in `1.4.9`) to
the balanced `CoupledSubMixer::SourcePrior::LowerRoot` (`4,978.4216 Ω`,
`sourceScale = 0.0623`, `diodeReferenceAmps = 139.8892 µA`) and recalibrated all
144 bundled digital `Output Trim`s (`3e39faa`).

- **Evidence (`youknow_probe_1_5_0` vs `1.4.16` `metrics.json`, C4, 48 kHz).**
  Switching back to `LowerRoot` eliminates `UpperRoot`'s `D6` negative-swing
  clamping into the `0 V` `SUB = 0` rail during `Tr19`'s open half-period:
  isolated 50% pulse `f_0/2` sub-harmonic leak drops from `−15.55 dBc` to
  `−110.16 dBc` (`−94.61 dB`), isolated 50% pulse RMS recovers from `+2.79 dB` to
  `+3.46 dB` relative to saw, `Saw + Sub 100%` RMS vs linear sum improves from
  `−2.89 dB` to `−0.35 dB` (with `Sub` H1 shift moving from `−3.63 dB` to
  `−0.30 dB`), and `warm_pad_ch2` low-end octave energy recovers by `+6.95 dB`
  in `32–63 Hz` (`−52.82` → `−45.87 dB`) and `+8.54 dB` in `63–125 Hz`
  (`−41.67` → `−33.13 dB`).
- **Preset trims & limits.** All 144 `factoryOutputTrimDb` and
  `productOutputTrimDb` entries (`Source/DSP/YouKnowPresets.cpp`) were
  recalibrated with `Tools/CalibratePresets.cpp` on `2026-12-13` to hold the
  `−36 dBFS ± 1 dB` playing-level reference across Direct and Original modes
  while keeping every 18-byte tone and analog `VR1` position untouched
  (`YouKnow.PresetLevels` passes). `SourcePrior::UpperRoot` remains explicitly
  selectable for diagnostic comparison; `OQ-15` stays open pending mixed-source
  and `WAVE`-node measurements.

## 2026-12-13 — Asymmetric MN3009 serviced-bias BBD transfer (OQ-03/04, 1.5.0)

Selected `ChorusBbdTransferProfile::ServicedBiasAsymmetric` as the product
BBD transfer in `ProductHardwareRealismProfile` (`75399df`, `c732313`,
1024-interval cubic Hermite table in
`Source/DSP/FrozenTables/BbdServicedBiasAsymmetric.inc`).

- **Circuit basis.** Roland's [Service Notes p. 19](https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=19)
  bias adjustment (`TP2` serviced to symmetrical clipping near `−8.3 V`,
  shifted `+0.8 V` from the `−9.1 V` minimum-THD point) drives the MN3009
  p-channel enhancement MOSFET source follower (`VDD = −15 V`, `Vth ≈ −2 V`,
  `RL = 47 kΩ`, small-signal gain `~0.85`) with square-law overdrive asymmetry
  `κ_2 ≈ 0.0207`. The transfer `f(x) = x / (1 + c1·(x/L) + c2·(x/L)^2 + |x/L|^p)^(1/p)`
  (`c1 = 0.240`, `c2 = 0.300`, `p = 10.3`) passes `0` exactly, remains strictly
  monotone over `[−2, +2]` normalized drive, and preserves the `±2.924 V`
  (`±1.1246614`) headroom ceiling.
- **Verified harmonics & invariance.** In `YouKnow.ChorusHardwareEvidence`,
  32,768-point transfer THD reads `0.4319%` at `0.78 Vrms` and `2.2071%` at
  `2.0 Vrms` (inside the conditional noise-deembedded Panasonic p. 38–40
  bracket). In the 96 kHz standalone Mode I `1 kHz −12 dBFS` probe
  (`youknow_probe_1_5_0` vs `1.4.16` `metrics.json`), `H2` rises from
  `−65.81 dBc` to `−48.83 dBc` (`[−53, −46] dBc` window), `H3` drops from
  `−50.52 dBc` to `−63.59 dBc`, and `H2 − H3` flips from `−15.29 dB` to
  `+14.75 dB` (`H2..H5` THD `0.3677%` / `−48.69 dBc`), while Mode I idle noise
  (`−87.4 dBFS` A-weighted) and LFO trajectory (`0.51675 Hz`, `±2.017 / ±1.923 ms`)
  stay unchanged. `ServicedBiasEstimate` and `Legacy03Percent` remain available
  for explicit comparison; installed bias and noise split remain `OQ-03`/`OQ-04`.

## 2026-11-16 — Low session rates run on a full grid (1.4.10)

The owner chose B by ear and asked that it ship. A was the shipping engine,
1.4.9 at `6b92c51`; B was 1.4.10, where the product profile runs the shared
circuits on the first oversampling rung reaching 44.1 kHz, so a 22.05 kHz
session runs at 2x with Quality 1x selected. Both letters rendered at a
22.05 kHz host rate as a freshly loaded plug-in plays (measured-chart
converter timing, Quality 1x, Circuit Rate Max, the default VCF solver,
64-frame blocks, velocity 100): factory A15 Moving Strings and A51 Lead I.
Each set was matched on whole-file RMS (B trimmed +0.011 dB and +0.003 dB),
then given one common gain to a −3 dBFS peak. The files are working
artifacts and are not committed.

A measurement already favoured B before the listening: against the same
engine at Quality 4x, B is within 0.06 dB in every band to 11.025 kHz, while
A is 4.6 dB (strings) and 5.3 dB (lead) low between 10 and 11.025 kHz. The
choice by ear licenses shipping the product floor and its cost, about a
44.1 kHz session's CPU at 22.05 kHz. It changes nothing at 44.1 kHz and
above, which render bit for bit as 1.4.9, and the raw engine keeps the
requested factor.

## 2026-10-05 — Select all five hardware-realism candidates

The owner accepted B by ear and requested that it become the product default
and be pushed to main. A was the frozen shipping DSP at `8f51dc8`; B enabled
all five candidates together: the original-board effective chorus timing,
the named Tr20/BA662 quiet-current model, nominal original-hybrid VCF
frequency coordinates, the coupled WAVE/SUB/D6/C56 mixer, and the
serviced-bias MN3009 transfer estimate. This licenses selecting the complete
B profile for the plug-in and maintained product renders. The former
product profile remains available to explicit `ProductFidelityProfile` diagnostic
fixtures; the former OFF build switch has since been retired.
The joint mixer solve and continuous six-card processing increase CPU cost,
including while idle; acceptance includes that model tradeoff, with no
general cost bound established by the listening comparison.

The comparison used the identical 25-second score, controls, reset seeds,
compiler, 48 kHz stereo/1× setup and settled thermal state. One whole-montage
stereo RMS match was reused for the excerpts. The signed difference was
matched B minus A; its normalized version received a single additional
montage-wide gain to match A/B RMS. These differences show what changed,
not closeness to hardware. The listening files remain frozen working
artifacts under `out/hardware-realism-2026-10-05/review-v2/` and are not
committed by this decision.

Mode I uses the existing recording-derived effective fit, about 3.3803 ms
centre, ±1.7618 ms at 0.51593 Hz; Mode II applies the schematic's rate ratio
to that excursion, about 0.83761 Hz. The latter remains an estimate. Tr20
uses the named 25 °C Toshiba 2SA1015 specimen and the drawn control resistors
and service standoff, giving a conditional 177.78 mV knee while preserving
the gain-service anchors. The mixer retains the measured 8.896 V SUB-only
aggregate and existing full-level balance; its approximately 4.98 kΩ source
resistance is the explicitly selected lower solution of two compatible
source priors, not a measured MC5534A impedance. The physical hybrid resistor
ratio supplies the pin-to-core conversion. The BBD curve's approximately
0.43% harmonic figure at 0.78 Vrms depends on a declared noise subtraction
from Panasonic's bias graph; the installed bias and noise split remain open.

The VCF selection replaces the six Borish replacement-card frequency fits
with the existing nominal original-hybrid/service law. It does not identify
original 80017A population tolerances or supply an original-card
resonance-versus-byte curve. Tr18's current model and resonance compensation
remain separately qualified estimates. Acceptance by ear changes the product
selection, not the evidence class of any parameter, and establishes no new
original-unit measurement.

## 2026-10-04 — Prioritize the main output

The owner directed further realism work toward LINE rather than PHONES,
retaining authorization to implement supported changes without a listening
vote. Select local antialiasing of the existing IC6 output-summer clip and
external GC1 control-resistor noise for the product. Each is committed
separately. This is delegated engineering selection, not a new listening
verdict or a capture of an original instrument.

IC6 keeps its existing provisional ±13.5 V swing/knee, sourced TA75558
slew and gain-bandwidth response. Reconstruction removes folded numerical
harmonics at coarse internal rates, without adding a physical pole or
changing amplifier calibration. Independent sine/harmonic checks separate
this benefit from the full instrument's noise and timing changes. Stereo
histories and wet-switch conductance context travel with the delayed signal;
host noise uses fractional conductance-power interpolation rather than
claiming an exact nonstationary noise-filter covariance.

GC1 uses the original jack board's R30/R32/R31/R165/C7 values and NEC's
typical control slope. Its stationary driving-point noise is represented
by independent white and correlated voltage sources, producing about
2.39 ppm RMS signal-gain modulation over 10 Hz–20 kHz at 25 °C. NEC's
intrinsic-noise test grounds GC1, so the external network is additional to
the retained intrinsic output floor. Ideal quiet IC28/supply sources,
negligible GC1 loading and the existing chassis-temperature proxy are
explicit priors; no device control noise or flicker spectrum is fitted.

Accept the output antialiasing delay: ordinary host rates report 120 samples
across quality selections, compared with the previous 72; the increment is
one millisecond at 48 kHz. Hosts at 176.4 kHz and above retain 41 samples.
The raw engine keeps both new features off for preserved references.

The output-stage oracle reduces selected folded-harmonic energy by at least
63.47 dB across 44.1/48/96 kHz, with wanted-harmonic magnitude error at most
0.00272 dB. The actual zero-noise hot LINE fixture reaches 11.43 V peak at
IC6 and has a −74.15 dBc aligned full-engine residual. Serial six-voice
48 kHz/1× cost rises about 4% over f18690f; disabled-path cost differs by
about 0.2%, with all nine reference hashes exact. These are local workload
measurements, not universal cost or real-time bounds. GC1's smaller paired
cost screens vary with order and concurrent load, including a 9.6% outlier;
they do not establish a separate cost bound.

The new review renders every passage through LINE against frozen f18690f,
including chorus switches, a loaded bright passage and hot six-voice chords.
Both builds use the identical score/compiler, settled thermal state, fixed
reset seeds and declared-latency compensation. Whole-file stereo RMS
matching removes a loudness advantage. The signed residual also contains
downstream stochastic noise retimed by the latency change; it is not an
isolated measurement of alias removal.

The final LINE montage has a −70.07 dBc matched signed residual, with
40.42 dB diagnostic boost. The hot-chord excerpt is −69.78 dBc with the
same boost; B starts at 4.5 seconds in its short A/B player. These are small
normal-level changes. The full montage's B starts at 23 seconds. Frozen
review files and source/build fingerprints remain under
`out/main-output-2026-10-04/review-v2`.

Validation: all 101 combined native Release CTests passed, including plug-in
processor and AU/VST3/CLAP bundle checks. Independent resistor-network and
harmonic oracles, actual decimator impulse timing, reference byte equality,
rate/quality changes, reset/RNG histories and allocation checks qualify the
two additions. The frozen comparison binds both committed DSP fingerprints
to one renderer/compiler and verifies the stereo 48 kHz PCM24 audio, exact
frame counts, RMS matching and unclipped playback.

## 2026-10-04 — Further mirror noise and amplifier circuitry

The owner requested further improvements and retained the earlier direction
to implement supported electronics changes without a listening vote. Select
five additions: BA662 Wilson output-mirror noise, degenerated tail-mirror
noise, finite Tr5 base-current drive, M5218L headphone-amplifier response and
sampled slew limiting, and its white-equivalent intrinsic noise floor.

The two BA662 additions use matched high-beta, quiet-control-current models
and the existing equal 500 ohm tail-resistor prior. The original-BA662 account
identifies Wilson mirrors; the OTA analysis and ALFA diagram corroborate
output routing. ALFA's 400 ohm resistors do not measure the original module's
parts, and no surviving original measurement of the inherited 500 ohm prior
has been verified. These additions apply to the
identified BA662s; no IR3109 mirror network is inferred. Tr5 uses the already
selected beta=150/0.6 V junction priors and retains the ideal saturated
endpoint. Original-unit beta, saturation and excess-noise spectra remain open.

PHONES uses the original 1984 M5218L data, rather than the later M5218A:
7 MHz, 2.2 V/us and 2 microvolts RMS over 10 Hz–30 kHz with a 1 kilohm source.
Its intrinsic white-equivalent power subtracts that source resistor's Johnson
noise to avoid counting it again. This is a deembedding convention, not an
identified flicker/current-noise spectrum. The finite pole is magnitude
matched with approximate phase; the slew bound only constrains sampled
voltage differences. There is no new clipping/current-limit estimate.

The new comparison uses identical MIDI, controls, reset seeds, settled thermal
state and declared-latency compensation against e752eff (DSP identical to
8f7c8a1). Both versions use the existing 32-ohm PHONES route. Whole-file RMS
matching and a separately boosted signed residual support review; the
grounded-volume floor passage also retains raw level metrics. This is an
engineering selection, not a blind listening verdict or new hardware capture.

The final continuation montage's matched signed residual is −47.66 dBc;
its diagnostic playback boosts that residual by 14.68 dB. The grounded-volume
PHONES floor rises 1.96 dB in the combined raw render. A separate floor audition
uses one shared gain, preserving that level change. Musical and bright-PHONES
passages change much less, as expected for these small circuit terms. Review
files remain frozen under `out/electronics-next-2026-10-04/review-v2`.

Validation: all 99 combined native Release CTests and 26 CI-packaging Python
checks passed; AU, VST3 and CLAP bundles built and passed host smoke checks.
Independent transistor/resistor nodal oracles, delayed temperature/RNG histories,
rate/quality and lifecycle checks qualify the five reductions. Tail-mirror
incremental CPU screens measured roughly 0.6–5.8%, with repeat-order timing
drift; this is not a universal cost bound.

## 2026-10-04 — Five electronic realism changes

The owner requested all five electronic changes and authorized engineering
selection without a listening vote. Select the nominal exponential Tr18
resonance junction, finite Tr4/JFET wet-switch drive, and bipolar-pair collector
shot noise for the product. Add the separate drawn PHONES circuit with explicit
32/80/300/600 ohm loads; LINE remains the session default. Transistor operating
priors are conditional estimates, and the collector term does not establish
unknown mirror, base-resistance or flicker noise inside the original hybrids.

Select the effective BBD output-packet covariance eta=0.9171323 from the
hash-checked #439522 recordings. One shared opposite-phase LFO and one global
covariance coefficient are used; locked held-out patches and frequency bands
improve spectral RMS error from 4.288 to 0.988 dB. Mode II, outside the fit,
improves from 4.146 to 1.068 dB. Validation remains conditional on fixed
observed-spectrum narrow-peak masking and phase/common-gain estimates from
even bands; the locked model is evaluated on odd residual bands. These are
one-unit spectral-fit results, not identification of microscopic storage/transfer proportions or proof of every
unit's noise spectrum. The existing A-weighted budget is redistributed through
the connected nominal reconstruction circuit.

Accept the OTA cost: native 48 kHz six/16-voice patch measurements increased
CPU by 33–45% at 4× and 52–55% at 1×. The Gaussian streams, local covariance
integration and its bounded reuse preserve the current-derived densities;
no amplitude or noise-bandwidth reduction is fitted to save work. Latency is
unchanged. PHONES background processing and BBD covariance each added less
than 1% in their separate paired fixtures. These are workload measurements,
not audio-deadline guarantees.

The review compares the preserved 724aaac source tree (identical in Source/ to
rebased b6c3544) with the final product using the same six-section score, compiler,
reset seeds and declared-latency compensation. The PHONES passage explicitly
selects 32 ohms. Whole-file stereo RMS matching removes absolute level changes;
raw manifests retain them. The signed and boosted differences contain all five
changes together. This is delegated selection, not a new listening verdict.

## 2026-10-03 — Five further realism changes

The owner explicitly requested implementation of all five proposed changes
and directed us to assume they sound better. Select the supported C41/R79
magnitude realization, nominal exponential Tr22 noise junction, and local
voice-VCA antialiasing for the product. Add session-selectable original
A-5/UART/B-2 performance timing and external cable/input capacitance; retain
Direct timing and 0 pF as their compatible defaults.

This is delegated engineering selection, not a listening verdict or a new
original-unit calibration. The shared before/final score is rendered through
the preserved e75f0bb and final product paths, with whole-file stereo RMS
matching and only declared processing-latency trimming. Original timing and
nominal cable loads are enabled in their corresponding excerpts. A separate
key identifies A/B, and a boosted residual exposes the total change.

Accept the VCA's numerical delay and cost: at ordinary host rates the product
reports 72 samples across quality settings, versus the previous 41. In the
six-voice 48 kHz/1× fixture, cost rises from 135.4 to 194.3 ms per audio second.
High internal rates bypass this stage. Circuit priors, source references and
remaining approximations are recorded beside the implementation.

## 2026-09-29 — Nominal nonlinear chorus followers

Select the forward-active exponential-current extension of the existing
2SA1015 support model under the owner's delegated evidence-based work.
It uses the same DC currents, β 200, 25 °C, capacitor network and 2.6 V
coordinate, with no new gain, noise or distortion fit. Current and loading
are solved together; this is not a waveshaper placed after the filters.
The ideal and finite-linear reference profiles remain available.

Independent physical-node and perturbation calculations qualify harmonics,
intermodulation and capacitor-charge continuity across output-load changes.
The initial endpoint-linear integration missed its 0.2 dB high-quality
second-harmonic limit; cubic residual integration passes the unchanged
limit, with a worst tested error of 0.026 dB. The reference solver itself
was refined where its third harmonic had not yet converged.

Accept the measured CPU tradeoff: roughly 17–20% over finite linear followers
in seven alternating pairs per quality/mode with hot six-voice material.
All twelve full-product six/sixteen-voice diagnostic cases have no solver
fallback; timing variability and the stress cases' above-unity output peaks
remain recorded. Lower numerical rates retain aliasing and response errors;
high quality is the fidelity choice. The current law does not establish
installed transistor rank, temperature behaviour, saturation or original-unit
large-signal transfer.

A separate complete-Chorus rate-convergence screen includes the moving BBD
clocks and recovered staircase. It exposed an end-of-interval clock-integration
bias; after correcting that integration, the nonlinear increment at 192 versus
768 kHz differs by 0.264–0.272 µVrms for the hot multitone against an approximately
1.4 mVrms increment. For the 15 kHz stress source, the increment is about
12 µVrms and its discrepancy is 0.486–0.561 µVrms. Doubling to 384 kHz reduces
those discrepancies by 12.6–12.8 and 23.8 dB respectively. No alignment or
amplitude fit is applied. The higher-rate implementation is not an independent
physical oracle, and the short window is not every LFO phase. Keep this limit
separate from the independent support-circuit accuracy tests.

Whole-file stereo RMS-matched A/B files use the preserved current product
as A, with separate unread keys. No new listening verdict is attributed to
the owner; selection follows the standing preference for the more complete
supported component model.

## 2026-09-29 — Nominal chorus transistor loading

The owner's delegated evidence-based work selects the named nominal 2SA1015
support circuit: finite transistor gain, reciprocal loading, collector-base
capacitance and the bias trimmer's source resistance. The complete shared
input loads both BBD branches; output capacitor charge survives wet switching.
This replaces ideal followers in the product, with the raw reference retained.
It is a supported circuit approximation, not an installed-unit measurement.
Transistor grade, Early effect, temperature dependence and large-signal
behaviour remain open.

The noise source and the captured-level scalar ×2.37 stay fixed. The new
reconstruction filters lower recovered wet hiss by about 0.76 dB. In the
same seven-patch capture check, mean hiss-to-note error moves from +0.50 to
+0.31 dB, but patch/channel RMS error remains about 4.2 dB; this is not a
new noise fit or proof of improved spectral agreement.

Select exact state transitions on the high-quality grid and a coupled,
per-capacitor prewarped bilinear mapping below it. Low-grid exact input gave
better signal-response accuracy but worse relative high-tone aliasing.
The selected mapping keeps the existing low-grid frequency-response tradeoff;
its absolute alias tones decrease against the paired current ideal reference.
An inherited ideal-profile historical limit at 88.2 kHz is missed by 0.020 dB,
while the paired current-reference increase is 0.55 dB, within the existing
1.5 dB change allowance. This is an explicit qualification of a new physical
profile; the historical raw-profile gate is unchanged. High quality retains
the absolute accuracy limits.

Whole-file stereo RMS-matched A/B renders accompany the work, with separate
unread keys. No new listening preference is attributed to the owner. Selection
uses the standing preference for the more complete supported model.

## 2026-09-28 — Further circuit completion

The owner's request to continue evidence-based fidelity work licenses these
nominal circuit selections; none is a new listening verdict or unit calibration.

- **Voice coupling:** select the C59 load implied by the existing BA662
  signal law, measured hybrid resistors and Roland's service targets. This
  replaces the R108-only upper corner with a conditional nominal 1.324 Hz
  at 25 °C. Each card keeps its inferred service trim during warm-up; the
  coupling filter does not apply the divider attenuation a second time.
  Finite buffer/input impedance, actual current-mirror gain and capacitor
  tolerance remain unmeasured. Raw reference defaults remain available.
- **Common-VCA output:** enable the drawn R16/C5 feedback pole in the product,
  preserving the existing magnitude-oriented numerical policy and separately
  output-referred noise calibration.
- **Chorus switching:** select the complete shared-capacitor circuit, including
  base-junction loading and BBD clock clamps, after independent nodal, state and
  bounded cost checks. Accept the additional chorus-off processing cost to
  preserve the circuit's capacitor and bucket history. The established junction
  and ideal-rail priors remain labelled; this does not settle installed switching
  times, leakage or restart phase. Raw reference defaults remain available.

## 2026-09-28 — Evidence-based hiss, pulse balance and output connections

The owner asked to research the remaining choices, reach reasonable confidence
and implement them. These are delegated engineering choices, not new listening
verdicts.

- **Hiss:** choose ×2.37, the A-weighted candidate from the 2026-09-22 set.
  Repeating the hash-pinned four-bank measurement through the complete product
  reproduced the old factor's +4.484 dB mean error over seven tail-free Mode I
  patches. The chosen factor removes 4.503 dB of hiss-source gain; the paired
  product render leaves +0.029 dB mean error. With the pulse correction also
  applied, that calibration pass's combined mean is +0.506 dB because some reference C4 notes
  become quieter; the idle floors are unchanged. The hiss coordinate is not
  refitted to that interaction. A-weighting follows the noise
  measure already used by Panasonic and HISS-100 and avoids treating the
  recording's extra low-frequency chorus energy as hiss. This licenses a
  level correction to one captured unit, not a spectral fit or a separate
  Mode II calibration.
- **Pulse:** choose ×0.857 on the pulse mixer leg alone. The identified
  #439522 take reproduces +1.340 dB pulse/saw error with the former product;
  applying the fixed factor leaves +0.019 dB. Three disjoint windows leave
  −0.020/+0.050/+0.032 dB without refitting. The MKS-7 service levels support
  the direction, while their broad tolerances do not identify an exact value.
  This is calibration to original DCOs through replacement filter/VCA cards,
  not proof of every original JUNO-106's balance. The raw engine reference and
  independently calibrated coupled-mixer alternative remain unchanged.
- **Output connections:** expose the nominal H/M/L selector and explicit
  receiver resistance, with High/Open as the compatibility default. The
  service drawing determines the passive source/noise law, including both
  coupling and jack capacitors and one shared load in mono. Selecting a load
  is the player's statement about the connected equipment; no unspecified
  input impedance is assumed. The existing magnitude-oriented digital filter
  policy remains approximate in phase and switching transients.

## 2026-09-22 — Correction: the hiss match was measured through a leaking window

Hiss B's factor, 3.98, does not match the captures it was derived from.
`Tools/AnalyzeChorusIdleFloors.py` measured each idle floor through a boxcar
periodogram. The hardware's idle floors carry a large sub-20 Hz drift while
the chorus runs, and the boxcar leaked it into the 20 Hz–20 kHz band: +1.1 dB
on the hardware, 0.08 dB on the model. The band also counts the hardware's
chorus-on energy below 200 Hz, which is not hiss; the chorus-off floor sits
18 dB under it there. The analyzer now tapers its window, and its self-test
fails the boxcar.

Measured again through the complete product, 3.98 reads +1.33 dB over the
full band and +4.48 dB A-weighted: the Mode I mean over the same seven
tail-free patches, both channels.

The choice stands: B chose to match the captured level. What reopens is which
measure of that level to match, and the physics does not settle it:

- **×3.41 (−1.34 dB)**, the corrected full-band match. It is the protocol
  that was accepted, but it still counts the non-hiss energy below 200 Hz.
- **×2.37 (−4.50 dB)**, the A-weighted match. That is the measure of
  Panasonic's MN3009 noise row and of the engine's own HISS-100
  normalization. Above 200 Hz it sits 0.39 dB under the hardware.

Neither fixes the colour. The captured line hiss is roughly flat over
0.2–2 kHz and about 5 dB higher over 2–8 kHz; the model's is white. Both were
rendered against the shipping 3.98 as a lettered set the same day, and the
product kept 3.98 until the delegated correction above. The Mode II numbers below were read
the same way. Corrected and A-weighted, the two usable patches read
L +4.7/+7.8 dB and R +10.2/+16.3 dB at 3.98, still too few to calibrate that
mode.

## 2026-09-22 — The PWM slider copies the loaded pot

The PWM range was checked against the hardware. The owner then asked the
plug-in's slider to "copy hardware". This is a product decision on
evidence, not a listening verdict.

- **Where the pot stops.** Roland's factory bank stores no PWM byte above
  105. Ten tones sit exactly on 105, while every other control reaches 127,
  so the programming unit's pot stopped at byte 105. The docs' earlier
  "near byte 101" was only where the byte-to-duty law crosses the printed
  95 %.
- **What that byte plays.** The identified unit's manual sweep of bytes
  0–105 follows the engine's law within 1.0 % duty at every byte. On the
  engine, byte 105 is 96.5 % (97.2 % on #439522), inside p. 19's 93–97 %.

Before this change, the plug-in's slider spanned all 128 bytes: full travel
sat at 8.3 on its 0–10 scale, and from 8.9 upward the comparator pinned and
the pulse fell silent.

The PWM parameter now ends at byte 105 (`YouKnowEngine::pwmPanelTopByte`).
- Its value is still the stored byte's image, so sessions and presets
  restore unchanged.
- A byte above the pot's reach, from an older session, a file or SysEx, is
  held at the top.
- Host automation lanes keep their normalized values and so now span the
  pot's range.
- LFO mode shares the slider, so the LFO sweep depth also tops out at 105.

The engine keeps B-2's whole seven-bit law for raw patches and the
hardware comparisons.

## 2026-09-22 — Noise, drive, hiss and Mode II chosen by ear

Four questions the new evidence narrowed but could not close. Each was
rendered as its own lettered set through the shipping product (48 kHz/4×,
block 256, Unit Character 1, Aging 0.5), with whole-file stereo RMS matched
to A and the keys unread until after the choice. A was always the shipping
engine. The owner chose B in all four.

- **Main noise level (OQ-16).**
  - A read Roland's "4Vp-p" TP8 noise trim as the whole trace, 6.6σ (σ 0.60 V
    against the 6 Vp-p self-oscillation).
  - **B read the bracket as the trace's dense core, 2.9σ, as the p. 19 figure
    draws it: ×2.281 (+7.16 dB) on the shared source.** #439522 measures
    2.88σ.
  - C was the conservative reading of the same figure, 3.45σ: ×1.917
    (+5.65 dB).
  - Trims: B −0.968 dB, C −0.647 dB. Material: a breathy pad, a bass line
    with a noise attack, and a resonant noise sweep.

  Licensed `MainNoiseCalibrationProfile::CoreBandTp8`, which the product
  selects. The σ convention is what was chosen; #439522 corroborates it,
  and nothing was fitted to that unit. The spectrum and the NOISE control
  law are unchanged.
- **Filter drive (OQ-15).**
  - A put the nominal saw at 6.50 Vp-p at TP8 against the 6 Vp-p VCA trim.
  - **B scaled saw, pulse and sub by 0.738 (−2.64 dB), putting the saw at
    4.83 Vp-p.** That is inside the MKS-7 Service Notes' 4.8 ± 0.5 Vp-p
    factory window for the same MC5534A/80017A voice; #439522 reads 4.88.
  - Trim: B +2.362 dB. Material: a full voice through an open filter, then
    a resonant envelope phrase.

  Licensed `ProductFidelityProfile::oscillatorLevelScale`, applied through
  `configureOscillatorLevelScale` with its reciprocal at the final digital
  boundary, as the VCA service gain's is. The change is therefore one of
  drive, not loudness, which is also what the level-matched set asked the
  ear to judge. Noise, self-oscillation and chorus hiss do not pass the
  scaled legs, so they now stand 2.64 dB higher against the oscillators:
  the ratio their own TP8 trims and the factory window imply together. The
  value is a sibling's factory window, not a JUNO-106 measurement. Pulse/saw
  still sits 1–2.5 dB above both references; that ratio was not under test.
- **Chorus hiss (OQ-03).**
  - A left Chorus Noise at its 29.86 % default.
  - **B matched the hiss level to four hash-pinned April 2026 bank captures
    of #439522, whose chorus board is original: +14.0 dB against the
    shipping engine.** Each patch's idle floor was measured against its own
    C4 note.
  - Trim: B −0.000 dB. Material: short plucks with gaps, through Mode I and
    then Mode II.

  What the choice licensed is matching the captured level; the number is
  measured, not chosen. The audition's +14.0 dB predates drive B, which
  lowers the notes into the chorus by 2.6 dB, so the factor was re-derived
  with the other three choices in place.
  `ChorusNoiseCalibrationProfile::IdleFloor439522` multiplies the Chorus
  Noise control by 3.98, which brings the Mode I mean over seven tail-free
  patches to 0.00 dB (L −0.43, R +0.43). That reading leaked; see the
  correction above. The panel keeps its range, and sessions keep their stored
  positions. B matches level only. The captured hiss is brighter: matched,
  the product's runs 9 dB hot across 0.5–2 kHz and within 1 dB above 8 kHz,
  and no mechanism for that tilt is modelled. The two Mode II patches, at
  +7.1/−2.1 dB, are too few to calibrate that mode.
- **Chorus Mode II (OQ-01).**
  - A left Mode II on the clone endpoints (3.9 ms ±2.5 ms, 0.898 Hz) while
    Mode I ran the 2026-09-17 blend.
  - **B put Mode II on the blend at the derived II/I rate ratio: 3.49 ms
    ±2.04 ms at 0.852 Hz.** The mode line changes only a timing resistance
    (p. 15). Anwander's JUNO-6/60 survey and the One-O-Six clone of this
    board agree that the switch changes rate only.
  - Trim: B +0.131 dB. Material: a held chord, then a melody, through
    chorus II.

  Licensed `OwnerBlend` to move Mode II as well. The rate ratio is derived;
  no Mode II was measured. I+II is a product extension that was not
  auditioned, and it keeps its summed-rate compatibility coordinates.

All four are product selections. The raw engine keeps its reference
configuration for the frozen fingerprints. The listening sets are not
committed. Together they carried fifteen factory programs 0.13–1.50 dB over
the bank's −28.5 dBFS gated ceiling. Their VR1 shaft trims were lowered to
the usual 0.05 dB below it, and their tone bytes are unchanged.

## 2026-09-15 — Adopt coupling B on circuit evidence

After the richer coupling audition, the owner delegated the choice:
"your choice - whatever is closer to hardware evidence (no matter what synth
exactly)". Select B for the product. This is an engineering choice authorized
by the owner, not a reported by-ear preference.

The selected C56 resistance is `4.7 kΩ || (24 kΩ + 1.5 kΩ)` = approximately
3.969 kΩ, giving 39.685 ms with 10 µF. It uses the documented hybrid network
in the existing low-frequency, stiff-source approximation. The sibling
JUNO-6/60 circuit supports that topology, with different resistors giving
8.291 kΩ (C). B therefore has the strongest applicable component basis of
the auditioned choices; the former 33 kΩ (A) was a voiced stand-in. Unknown
WAVE source impedance and active feedback dynamics remain outside this
one-pole reduction. This decision does not add a full mixer circuit or identify
its missing voltage scales.

The plug-in and maintained product renderers select B centrally, including
restored sessions and preset recalls. Raw-engine reference fixtures retain
33 kΩ; explicit comparisons can still select A or C. The prior audition files
remain frozen, and new audition keys report their current product baseline.

Retain the product's finite-linear oscillator reset. The rejected exponential
B used a 2.2 kΩ misreading of the sibling's 2.2 Ω resistor, and has no valid
claim to improve hardware fidelity. The corrected sibling circuit supports
a future transistor-drive/amplifier model; it does not justify promoting that
resistor-only candidate. No new reset default is selected by this decision.

## 2026-09-15 — Coupling and reset auditions: no clear preference

The owner reported no clear winner in the first coupling A/B/C set: C sounded
"a bit darker", but the difference was small. The reset A/B set also produced
"no big difference", with the qualification that its musical material might
not be the best way to judge it. Neither response selects a candidate or
establishes that the mechanisms are inaudible in other patches.

The coupling set compared the existing C56 effective resistance of 33 kΩ (A)
against approximately 3.969 kΩ (B, original-module reconstruction) and
8.291 kΩ (C, JUNO-6/60 input network). B and C are low-frequency input-load
estimates with an ideal stiff source. All three use the existing stateful
10 µF coupling model; this test changes its time constant, not the number of
components simulated.

Reset A used the product's finite linear discharge. B used the exponential
comparison circuit with a resistor then described as a borrowed JUNO-6/60
2.2 kΩ value, an ideal
zero-volt clamp, and a 10.131374409 µs gate window. That window is the
`ln(100) RC` settling convention for nominal 1 nF, not a measured MC5534A gate
duration. This changes the discharge trajectory and its endpoint together.

**Correction after re-reading both original sibling drawings:** R35 prints
**2.2 Ω**, not 2.2 kΩ; the edge-drive return R34 is **10 kΩ**, not the 47 kΩ
stated in the first key. The first reset B therefore has no valid basis for
its claimed borrowed resistor. Preserve the files and listening verdict as
history, but withdraw that candidate from product consideration. A replacement
must represent the transistor drive and amplifier slew/recovery that matter
with the actual small series resistance. This correction concerns a schematic
reading error, not a rejection of sibling evidence.

Both sets used identical controls, note events, seeds and the product signal
path at 48 kHz/4×, with whole-file stereo RMS matching. The original auditions
remain frozen under `out/sibling-circuit-auditions-2026-09-15/`.

The owner favors simulating additional credible components because their
interactions may create subtle differences in complex patches. This is a
modeling direction, alongside the accepted use of documented sibling evidence,
and is not a claim that either first-round candidate sounded better. The owner
also explicitly authorizes researching differences between sibling instruments
and judging whether those differences materially affect each proposed transfer;
evidence is not rejected merely because it comes from a JUNO-6 or JUNO-60.
An inconclusive A/B does not veto an otherwise supported, more complete model
or require a separate letter selection before implementation. Retain
the current product defaults for now. The follow-up coupling audition uses richer
modulation and overlapping voices with the same candidate parameters, so that
only the test material changes. More exposed reset material is available in the
renderer, but the invalid first-round reset coordinates are not rendered again.

## 2026-09-14 — Retain timing A pending a hardware comparison

The owner heard the six-voice unison timing pair as "pretty close" and
requested whichever is closer to original hardware, without preferring a
letter. A used the shipping `MeasuredChartGeometry` profile; B used
`FirmwareControlNoInterrupt`. The pair used identical MIDI, seeds, controls
and the product signal path at 48 kHz/4x, with settled temperature and
whole-file stereo RMS matching.

Retain A as the product default. B has stronger evidence for nominal
instruction placement and branch-dependent execution, but omits real ADC
interrupt work, alternating ADC-bank service and serial-interrupt timing.
The recovered B-2 ADC vector and handler alone consume 172 nominal states
(43 microseconds at the model's 4 MHz state rate), before automatic entry;
that is not a constant correction that can simply be appended to each pass.

A working probe found B's idle/held-single-voice passes around
4.154–4.175 ms and held-unison passes around 4.199–4.215 ms. A retains the
4.2 ms reference. The existing one-unit LFO-derived 4.231–4.304 ms estimates
use different conditions: they do not provide a matched comparison or prove
which complete audio output is closer. A's intra-pass proportions also remain
drawn chart geometry, not measured timestamps. Keeping A preserves the
established default while the user's hardware-match criterion is unresolved;
it does not establish A as physically superior to B.

B remains available for timing comparisons. Adoption requires evidence that
its complete timing, including the omitted work or an explicitly qualified
approximation, improves hardware agreement. No tone parameter, default,
phase randomization or independent voice detune changes in this decision.

## 2026-09-11 — Adopt filter-card and HPF candidate B in the product

Following confirmation that the other three round-two B corrections were
active, the owner requested: "do the filter and hpf models as well".
This selects the remaining two B candidates as product defaults:

- Filter: A was the nominal card calibration; B assigns the serviced
  #439522 capture's fitted FREQ/WIDTH/current-ceiling coordinates to six
  card slots. C was recorded hardware context, not another software option.
- HPF: A was the legacy network; B is the coupled C14/IC3/HPF circuit at
  110 ohms switch resistance. C used 240 ohms.

The plug-in, ten maintained demos, composition, calibration product renders,
preset-score renderer and factory-preset audit use the same product selection.
Nominal raw-DSP defaults remain available for component reference tests and
controlled comparisons. No host parameter or session-format field is added, so restored
sessions also use the new product model. Existing Unit Character and Aging
settings still apply to the measured filter base; their combined sound is not
a literal replay of the captured unit.

This is the owner's product direction; no blind listening verdict was
reported. The serviced unit has Borish replacement cards, and its single
sweep does not establish original-card population tolerances or drift.
The 110-ohm HPF coordinate is a datasheet comparison point, not a measured
installed resistance. Neither adoption closes those calibration questions.

## 2026-09-11 — Confirm the three adopted round-two B defaults

After reviewing the explanation of the circuit and measurement evidence,
the owner confirmed: "ok then, use B then". This confirms the three B
corrections already enabled in the September 8 fidelity round:

- PWM smoothing: A used the previous two control time constants; B uses
  the corrected feedback and output resistor/capacitor assignments.
- Chorus noise: A omitted random held steps from BBD reconstruction;
  B reconstructs those steps with the deterministic signal.
- Filter service trim: A changed the cutoff correction with live RES;
  B keeps each card's full-RES service calibration fixed as RES changes.

The approval retains these defaults. It followed the evidence explanation;
the owner did not report a blind listening result, so this entry records no
by-ear preference or new measurement. The optional serviced six-card VCF
profile and finite-resistance HPF comparisons were outside those three
adopted defaults and remained opt-in at that decision. The later decision
above adopts them as well.

## 2026-09-05 — Release defaults: Quality 1× and Aging 50%

At the product owner's request, new plug-in instances use Quality 1× and
Aging 50%. This replaces the August 28 choice of 4× as the opening quality
setting. The lower factor reduces CPU use; 2× and 4× remain available, and
the existing numerical quality gates remain unchanged. Saved sessions retain
their choices. Aging remains an instrument setting preserved by preset recall
and INIT; the raw DSP defaults and reference audit fixtures are unchanged.

## 2026-09-05 — Schematic coupling bound and preserved chorus control state

The [research assessment](research/modeling-research-2026-09.md) reviews current
virtual-analog methods through DAFx 2026. The strongest next direction is
bounded identification of the existing circuit against held-out original-unit
recordings. Neural residuals, generated wave-digital kernels and adaptive DAE
solvers remain experiments with explicit admission criteria; none is added
merely because it is recent.

Roland's p. 13 module drawing resolves a previously unread resistor: C59's
1 µF coupling feeds VR27's 50 kΩ rheostat and then R108 82 kΩ before pin 9.
The former 33 kΩ load was below that series minimum. The conservative nominal
endpoint is now 82 kΩ, reducing the corner from 4.823 to 1.941 Hz. VR27's
setting, source/input impedance and capacitor tolerance remain unresolved.
This corrects low-C/16′ attenuation by 0.302 dB while changing the 248 Hz
service gain by only 0.0014 dB. Continuous RC oracles qualify the actual
production step and frequency response. The SUB-step tail regression now uses
the analytic three-RC response instead of its obsolete 33 ms assumption.

The fast chorus bypass used to freeze C16/C13 after the wet gain reached zero.
Its mute drive now uses the same update as continuous processing while the
BBD audio is skipped. The old implementation reopened 1.917 ms early after a
one-second Off interval at 48 kHz; the corrected switch state matches the
reference on every tested sample at 48/192 kHz, including interrupted charge
intervals. This preserves the existing approximate circuit equations and
does not claim to measure a real unit's switching time.

The [updated hardware benchmark](validation/hardware-validation.md) uses shared
20 Hz–20 kHz measurement bandwidth and retains a reproducible analyzer for
the later noise/true-self-oscillation capture. The final nominal deficit is
still 8.299 dB for that ratio; the nominal noise/saw deficit is 11.683 dB in
the earlier calibration sequence. No gain correction was fitted to those
results. The shipping kernels now have an explicit renderer mode; at the
same character setting they change the later ratio by only 0.001435 dB.
The [tracked record](https://github.com/protocodus/virtual-instrument-youknow/blob/2fbfee540eb41953d3d2f555904ec05ae3938e67/Docs/benchmarks/hardware-2026-09-05.json) pins the input,
source, renderer and output identities. One serviced replacement-card unit
still cannot establish original-card fidelity or market leadership.

The complete 128-preset product-level audit exposed eight gated-ceiling
violations after the C59 correction. Only their existing VR1 positions were
reduced; all original tone bytes and other controls stayed fixed. Full-score
rerenders of A21/A22/A48/A63/A66/B56/B64/B76 pass, and the other 120 rows
remain unchanged. The final bank peaks no higher than −7.065 dBFS and reaches
at most −28.512 dBFS gated, within the existing −1/−28.5 dBFS contracts.
The maintained demos, full metrics and fixed previews were regenerated.

## 2026-09-04 — Identified hardware comparison and complete-voice calibration

The [hardware validation report](validation/hardware-validation.md) supersedes the noise
certainty in the entry below. The corrected 96 kHz calibration recording from
Juno-106 #439522 (Borish replacement voice cards, serviced 2022) puts noise
relative to saw about 11.7 dB above this model, independently corroborated by
another same-gain noise recording. The pulse level differs by about 1.3 dB;
the default sub level agrees within about 0.2 dB. No source level was fitted
to this one restored unit. Original-card TP8 captures remain necessary to
resolve the noise level and original-module drive; OQ-16 is reopened as P0.
A later same-file noise/isolated-self-oscillation take confirms an 8.33 dB
noise deficit against the nominal model, removing the ambiguity of a
noise-driven resonance reference.

The recording's exact Manual SysEx messages also exposed the codec's missing
program/manual byte. New exports use documented 24-byte Manual frames;
numbered hardware dumps and earlier YouKnow exports are accepted. The
live MIDI path and calibration-take generator share that correction.

Separately, fixed per-card FREQ/WIDTH calibration now absorbs the static
capacitor, converter and thermal errors that were previously added after
the final trim residual. The full output, at the declared ten-minute service
state and with random wander suppressed, improves from about 53 cents worst
error to under 6 cents at the twelve 248/992 Hz check points. This is a
service-procedure result, not a fit to the recording. The chorus's output
coupling load now follows the modeled mute transistor's delayed state,
correcting its previously premature load change. Unit Character text no
longer claims a measured hardware population.

## 2026-09-04 — Earlier noise crest-factor interpretation (certainty withdrawn above)

Twenty further factory presets compared against KR-106 put three of them 13 to
15 dB apart where the other seventeen sat inside a 5 dB band — and all three
were the noise-only patches, A67 Shaker, A84 Dust Storm and B18 Noise Sweep.
Measured directly, noise at full against saw at full within each instrument so
the chain cancels, KR-106 reads +4.66 dB where this engine reads −9.99: a
14.7 dB gap on one leg. The control law's *shape* agrees almost exactly (at
byte 64 against 127, −6.50 against −6.32), so the disagreement is where the
whole leg sits, not how it moves.

**The service manual anchors both ends of a ratio that settles most of it.**
p. 19 s. 9 trims NOISE for 4 Vp-p at TP8; s. 6 trims VCA GAIN for 6 Vp-p at
TP8 on the self-oscillating filter. Saw is never measured there, but noise
against self-oscillation is fixed by Roland at both ends, and it is measurable
on any model:

| | noise / self-oscillation at TP8 |
| --- | ---: |
| KR-106 | −2.86 dB |
| here | −11.81 dB |

**What each implies about reading a scope.** A 6 Vp-p sine has 2.121 V RMS, so
each ratio names an implied noise RMS, and the spec's 4 Vp-p marks ±2 V:

- KR-106 implies 1.526 V RMS, so its 4 Vp-p band is **±1.31 σ**, which would
  contain 81 % of the samples. The trace would visibly spill well past the
  marks. That is what reading a noise peak-to-peak as though it were a sine
  produces: the naive reading predicts −3.52 dB and KR-106 sits 0.66 dB from
  it.
- This engine implies 0.545 V RMS, so its band is **±3.67 σ**, containing
  essentially all of them. A scope trace of Gaussian noise shows roughly ±3 to
  ±4 σ depending on persistence, so this is the conventional reading and it
  sits inside OQ-16's own −8.5…−12.6 dB bracket, near its quiet end.

**So nothing moves, and for once the reason is not caution.** The gap is not a
disagreement about the instrument; it is a disagreement about what a
peak-to-peak figure means for noise, and one of the two readings is physically
wrong. A ±1.31 σ band is not a reading a technician can take off a trace.

**What that leaves.** The 14.7 dB noise-against-saw gap decomposes as about
8.95 dB of this crest-factor difference and about 5.7 dB of saw-against-self-
oscillation, which is OQ-15's drive coordinate and unanchored on both sides —
the same coordinate the sub sits on. Worth recording beside it: a single aged
unit's account measured its own noise trim 3.52 dB above the 4 Vp-p spec, so
drift moves this in the loud direction too, and the 2026-08-19 A64 corpus work
independently read this project's noise as quiet against the sub. Both point
the same way as KR-106 and neither reaches 9 dB. A TP8 crest-factor capture is
still what closes it.

## 2026-09-04 — The output uses 2.5 dB more of the range, and why not 18.7

The owner reported that KR-106 is much louder, and it is: on A11 with the same
notes, each instrument at its own default, KR-106 reads −17.5 dBFS RMS where
this engine at **maximum** volume reads −36.2. An 18.7 dB gap, and the volume
knob is not the cause — maxing it changes nothing, because the gap is in where
0 dBFS sits.

**The cause is this project's own convention, not a defect.** Digital full
scale was the output summer's clipping asymptote and nothing else, which is the
most defensible ceiling a model can pick because it invents no limit the circuit
does not have. But it is a headroom policy, not a loudness one, and a real 106
only approaches that rail when driven hard, so ordinary patches sat 22 dB below
full scale. Output calibration is explicitly a product convention rather than a
JUNO-106 voltage, so this is a product decision, not an evidence one.

**The first sizing was wrong and the suite caught it.** Sized against the
factory bank's own peak headroom the answer is 8.5 dB, because the loudest
preset peaked at −9.54 dBFS against the −1 dBFS ceiling the audit enforces. But
the bank's presets carry their own VR1 attenuation, so the bank's headroom is
not the instrument's. A six-voice chord with saw, pulse and sub on and both VCA
LEVEL and VOLUME at maximum — ordinary playing, not an extreme — peaks 3.0 dB
below full scale. At +8 dB that chord reads +4.99 dBFS. An instrument that
clips when a player holds a chord with the volume up has traded one defect for
a worse one, and the output corpus's overload guards fired on exactly that.

**2.5 dB ships.** The chord lands at −0.51 dBFS with zero overloads, the
loudest factory preset at −7.04, and the only fixture still crossing full scale
is the solo-unison headroom probe that crossed it before. It is a pure
post-clip scalar applied after every modelled nonlinearity, so no timbre, no
saturation point and no internal headroom relationship moves; only where 0 dBFS
sits, which is why it belongs in the unreleased 1.1.0. The absolute −31 dBFS
gated ceiling moved to −28.5 with it, because an absolute figure that does not
travel with the reference stops describing the same loudness.

**The remaining 16 dB is not headroom this instrument has.** KR-106's own mixed
patches measure +10.7 dBFS at its default master: it overflows full scale and
relies on the host to pull it back. That is a legitimate choice for a float
output with no limiter, and it is available here for the asking, but it is not
made silently.

**Bank balance is unchanged, deliberately.** The 27.85 dB spread is dominated by
patches that are genuinely quiet — Hand Claps at −58.9 dBFS gated, Dust Storm
−54.3, Shaker −49.0 — and A11 sits at the 0.80 trim cap already, so it is quiet
because the patch is quiet rather than because anything attenuated it. Raising
those means inventing gain the instrument does not have, against this project's
own stated position that the bank's level differences are measurements rather
than targets, and VR1's remaining 2.25 dB of travel could not close 28 dB in
any case.

## 2026-09-04 — The sub coordinate moves to KR-106's reading, on the owner's decision

`subMixVolts` 5.0 -> 7.57. **Chosen by the owner** from four options after the
sanity check below put this project's sub-against-saw at +4.89 dB where
KR-106 reads +8.49 and Arturia's Jun-6 V reads +6.87, frequency-matched at
261.63 Hz so any response difference cancels exactly. The owner chose to follow
KR-106, the one of the two that models the 106 rather than the JUNO-6.

**It stays voiced, and the reasons it cannot be promoted are worth writing
down, because the temptation later will be to forget them.** Two models cannot
close an open question. The two disagree by 1.6 dB about the size of the
correction. KR-106's own pulse reading is the outlier against both other
models, so its internal balance is not a reference either. And this project
already consumes KR-106's measurements elsewhere, so **citing KR-106 as
independent corroboration of a number copied from KR-106 would be circular** —
the value is now shared, and a shared value cannot later be presented as
agreement. What actually changed is that the former value was the outlier on
the one source coordinate this project has never had an end-to-end anchor for.
OQ-15's take 03, recorded from an identified unit, is still what settles it.

**Three places restated the coordinate as a literal and would have gone
silently wrong.** The DCO-scan audit's analytic Fourier reference stated the
divider's rails as `10.0`; the startup C56 pre-charge test expected
`6.0 + 5.0 * subTarget`; the SUB-jump test expected a volt figure and a volt
settling bound. All three now read the constant, so re-voicing it moves the
expectations with it instead of leaving them describing a waveform the engine
no longer produces. The audit's own strict cell confirms the repair:
`strict_waveform=sub` agrees with the independent reference to 0.0004 dB.

**What it cost the bank.** Eleven presets crossed the -31 dBFS gated loudness
ceiling, worst A66 Timpani at -27.56, because the bank had been trimmed to sit
just under it at -31.01. Their VR1 shaft trims were lowered by the minimum
each needed, from -0.09 dB on A48 to -3.52 dB on A66; the trims remain
attenuation-only and no entry exceeds the 0.80 panel default. The full audit
then passed for all 128 presets. The six-row output corpus was re-pinned, with
the waveform-free self-oscillation row unchanged to six figures as the negative
control because that fixture runs the sub at zero.

## 2026-09-04 — Sanity check against KR-106, driven directly

The calibration takes were rendered a third time, through **Ultramaster
KR-106**, a GPL3 JUNO-106 model whose author calibrated it from hardware
measurements, firmware analysis and factory schematics. This pass was not
handed to an operator: a small offline AudioUnit host drives the plug-in
directly, sets all 56 parameters, plays a sample-accurate score and writes
float WAVs, so there is no DAW tempo to be overridden, no panel set by hand,
no bounce region and no demo build. Its three switch-valued parameters were
decoded by measurement rather than assumption. Nothing clipped: every ratio
below is identical to 0.01 dB across a 12 dB change of its master volume.

**KR-106 is not an independent witness everywhere.** This project already
cites it as a source for the chorus click-timing series, the code-to-frequency
and sustain tables and the factory tone transcription, and the shipped chorus
sweep trajectory *is* its measurement. On chorus delay a comparison is
therefore partly circular. On mixer levels, the filter and the amplifier it is
independent: nothing here was taken from it.

**Where the two agree, within the tolerance a sanity check asks for:**

| quantity | KR-106 | here |
| --- | --- | --- |
| VCA LEVEL, 32-byte steps | −4.88 / −9.92 / −14.96 dB | −5.13 / −10.43 / −15.73 |
| High-pass cut II / cut III | −8.4 / −17.4 dB | −9.5 / −18.8 |
| NOISE byte 64 re 127 | −6.50 dB | −6.32 |
| Resonance peak, mid travel | 15.1 / 22.9 dB | 14.5 / 20.0 |
| Chorus mode ratio | 1.63623 | 1.62348 (+0.79 %) |

That mode ratio is the pass's best result. This project derives 1.6234799 from
the mode switch's own T-network; KR-106 lands 0.79 % away and the audited
Roland Cloud model landed 0.10 % away. Three sources within about one percent
is real corroboration of a derivation, on the one quantity no chain can
distort. The absolute rates spread wider — 0.5144 and 0.8417 Hz here against
this project's derived 0.5533 and 0.8983, about 7 % slower, with Roland Cloud
2 % slower — and this project's come from printed component values, so they
stand.

**Where they differ and this project is better anchored, so nothing moves:**
self-oscillation lands on 247.1 Hz here against KR-106's 242.4, where the
service manual prints 248 Hz at converter code 6272 — 0.4 % against 2.3 %. The
high-pass corners are MNA-qualified against the drawn network, the VCA LEVEL
law follows NEC's −5.9 mV/dB, and the NOISE deadband follows Tr22's drawn
grounded-base onset, where KR-106 tapers instead of cutting off.

**One quantity is the other way round, and it is the one with no anchor at
all.** Frequency-matched at 261.63 Hz, so any response difference cancels
exactly:

| ratio | KR-106 | Arturia Jun-6 V | here |
| --- | ---: | ---: | ---: |
| pulse / saw | +4.65 | +6.21 | +6.51 |
| sub / saw | +8.49 | +6.87 | +4.89 |

On pulse this project and Arturia agree within 0.3 dB and KR-106 is the
outlier, so nothing moves. On sub this project is the outlier, low, against
two independent models that bracket it 2.0 to 3.6 dB higher — and
`subMixVolts` is, by this project's own comment, the coordinate with no
end-to-end anchor. Its history says the same thing twice over: it moved on the
owner's decision in August and was reverted when the recording behind it could
not be shown to reproduce its patch. It is not moved here either, because two
models cannot close a question and because the two disagree by 1.6 dB about
the size of the correction. It is put to the owner as the one candidate this
pass produced.

## 2026-09-04 — First calibration takes rendered, and why nothing moved

Nine of the calibration takes were rendered through **Arturia's Jun-6 V** and
compared against this engine's own renders of the same files. A software
instrument is a model, not the instrument, so by the tool's own protocol this
pass can corroborate or contradict and nothing more. **No constant moved.**
What it produced is a comparison, recorded here so a later pass does not have
to redo it or, worse, mistake it for a measurement.

**The reference is two steps removed, not one, and that is the pass's main
result.** Jun-6 V models the JUNO-6, a sibling instrument, and the two do not
share this circuit. The 106 generates saw, pulse and sub inside the potted
MC5534A and sums them on one WAVE node, with only the sub's R101/D6/R102 leg
external; the JUNO-6 (CPU BOARD p. 9, MAY.10,1982) builds the same musical
function discretely — a TL082 integrator whose ramp the drawing labels 12 Vp-p
at TP3, an IC15 4013 divider for the sub, and TR2/TR3/TR4 as switches, each leg
reaching the summing node through its own printed resistors, the saw through
R37 15 kΩ and R24 68 kΩ. Those proportions are Roland's for the discrete
instrument, and the project has already settled once that a sibling drawing
describes the sibling rather than the hybrid: the same reasoning retired the
10 kΩ/47 kΩ reading of the resonance network in favour of the 106's own.

So a sub-to-saw balance measured on a JUNO-6 model is evidence about the
JUNO-6's mixer proportions, which are drawn and different, not about the
106's, which are inside a potted chip and are exactly what OQ-15 is open on.

**Method note.** The renders came back at exactly 2x speed: the DAW applied its
own tempo instead of the file's 60 BPM meta event, so every note is half as
long and half as far apart. Pitch and spectrum are untouched by that, so the
level and harmonic results stand; anything whose measurand is a time does not,
and take 09 was not rendered anyway. Every figure below is frequency-matched —
the same spectral line in both takes, so a chain EQ cancels exactly rather than
approximately — and each is confirmed at two different frequencies.

**Pulse against saw agrees.** At 261.63 Hz the reference reads +6.21 dB and
this model +6.51; at 130.81 Hz, +6.13 against +5.98. Mean disagreement 0.1 dB.
Two of the three source coordinates therefore stand in the same relation in an
independent model of the same circuit.

**Sub against saw does not.** At 261.63 Hz the reference reads +6.87 against
this model's +4.89; at 130.81 Hz, +7.04 against +4.80. The reference's sub sits
about 2.1 dB above ours relative to the saw, consistently. Take 03's isolation
was verified rather than assumed: in the reference the played pitch sits 61 dB
below the sub's own fundamental, so saw and pulse really were off.

That finding is **not** adopted, for two independent reasons. The first is the
instrument difference above: the JUNO-6 proportions this leg with its own
printed resistors. The second is already on record. On 2026-08-19
`subMixVolts` moved 5.0 -> 2.0 against a hardware recording of A64, and that
move was then reverted because the recording could not be shown to reproduce
the patch it was named after — the sliders are not motorised, so a recording
witnesses the slider, not the stored byte. The withdrawn hardware finding said
the sub was too LOUD; this sibling model says it is too QUIET, by a comparable
margin in the opposite direction. Two weak and opposed readings leave OQ-15's
sub coordinate exactly where it was: the one source level with no end-to-end
anchor, waiting on take 03 recorded from an identified 106.

What the pulse agreement is worth is correspondingly narrower too. Two
instruments that proportion this mixer differently landing within 0.1 dB of
each other on pulse-against-saw is a weaker coincidence than it first reads,
because both may simply put the two switched legs on equal resistors — which
the JUNO-6 drawing does, and which the 106's WAVE node does by construction.

**Three places the reference differs where this model has a derivation and it
does not**, all recorded as confidence rather than as defects:

- Self-oscillation pitch. At the same panel the reference's filter sits about
  1.7 octaves above ours; ours lands on 247.9 Hz where the service manual
  specifies 248 Hz at converter code 6272. The check point is Roland's own.
- Noise spectrum. The reference's noise is flat to 8 kHz; ours falls away
  above it, which is C41/R79's 4.82 kHz pole read off the module drawing.
- Noise deadband. The reference produces noise at stored byte 4; ours is
  silent below byte 6, from Tr22's drawn grounded-base onset. A model that
  scales noise linearly from zero is the expected default, not a
  counter-measurement.

**The factory route does not survive a different instrument either.** Take 13
selects factory program A11 and exists so that a session with no SysEx path
still compares identical tone bytes on both sides. Jun-6 V does not carry the
106's bank, and the re-rendered take proves the patch differs rather than
merely suspecting it: A11's stored bytes are 16', saw only, sub and noise at
zero, with no LFO reaching any destination, so this engine sounds MIDI 36 at
32.7 Hz; the reference sounds it at 65.4 Hz, an octave up, and breaks the held
fourth note into five bursts at about 2 Hz, which A11 has no modulation path to
produce. Two independent disproofs, so takes 13-15 are void on any instrument
without the 106's own bank.

**A11 re-rendered through a JUNO-106 emulation is the first like-for-like in
the exercise, and it carries two signals.** Unlike the Jun-6 V attempt, this
one plays A11's own stored bytes: all four notes land within a few cents of
this engine — 32.7, 65.3, 130.3 and 261.7 Hz against 32.7, 65.5, 130.1 and
263.2 — including A11's 16' range, and the note windows agree to about 30 ms
once the tempo was corrected. So the patch, the octave and the score are
common ground, and what differs afterwards is the instruments.

*Level against pitch differs systematically.* Referred to each take's own
first note, so the chain cancels, the reference reads +0.00, +2.92, −1.62 and
+1.85 dB across the four notes where this engine reads +0.00, −1.28, −3.52 and
−2.63. The reference's level rises with pitch about 4 dB more than ours over
three octaves, consistently rather than at one note. A coarse brightness
measure — the harmonic at which the series has fallen 20 dB, which the hiss
floor cannot reach — puts its filter corner rising 0.894 octave per played
octave against this engine's 1.111, where A11 stores VCF KYBD at 86/127. The
two observations do not obviously point the same way and the cause is not
isolated here; what is solid is that on identical stored bytes the two
instruments distribute level across the keyboard differently.

*The idle floor is 14.6 dB higher relative to signal*, at a signal-to-idle of
48.4 dB against this engine's 63.0, and 97.8 % of its idle energy sits above
2 kHz against our 72.6 %, rising to a 4–8 kHz peak. That shape is what BBD
hiss looks like, and A11 has chorus I engaged, so the natural reading is
OQ-03's chorus noise — where this project's 29.86 % default is declared
session-compatibility policy rather than anything derived. It is not adopted,
and not only because the reference is a model: the render came from a demo
build, and a demo that injects noise and a chorus that models more hiss are
indistinguishable in a single take with the chorus on. One file separates
them, and it was rendered: A11 again on the same instrument with the chorus
switched off, twice.

**The floor collapses, so the noise is chorus hiss and the take stands.** With
chorus off the reference is silent in every idle window — take A reads
−95.3 dB with none of its energy above 2 kHz, which is a release tail rather
than a floor, and take B is literally all zeros. With chorus I the same
instrument on the same patch reads −77.7 dB, 97.8 % of it above 2 kHz, and it
is present *before the first note*, so it is neither a tail nor a bounce
artefact. Engaging the chorus raises the idle floor by 17.6 dB. Two takes were
supplied specifically so an artefact could be told from the instrument; they do
not subtract to nothing — the oscillators free-run, so the notes differ in
phase and level by over a decibel — but neither carries any high-frequency
floor at all, which is what the question needed.

Referred to each take's own first note so the chain cancels, signal-to-idle is
47.6 dB on the reference against 64.4 dB here: **the reference carries 16.8 dB
more chorus hiss.** Its spectrum differs in shape too, rising 13.3 dB into the
4–8 kHz octave where this model's is nearly flat and falls away above 8 kHz
under its own reconstruction filters.

**It does not move the default, and the reason is arithmetic rather than
policy.** 16.8 dB above this model's 29.86 % default is about 207 % on its own
HISS scale, whose 100 % is pinned to the 0.2 mVrms figure Panasonic prints as a
*maximum*. A reference sitting at roughly twice a part's own maximum row is
voicing hiss for character, not reproducing a datasheet, so it cannot argue
this model's default upward. What it does establish, for the first time from
something outside this project, is that another 106 emulation treats this hiss
as far more audible than the shipped default does — and OQ-03 already records
that 29.86 % is session-compatibility policy rather than a derived value. The
measurement that would settle it is unchanged: a silent-patch capture at the
mono jack of an identified unit, chorus off then chorus I.

**One take returned nothing usable.** Take 06 sweeps the cutoff with the filter
envelope, and in the reference the high-to-low band ratio stalls 39.8 dB below
what that same instrument reaches with its filter wide open in take 04 — so its
filter never opened, and the take measures its ENV-to-VCF path rather than the
cutoff law. Whether the panel was mis-set or its envelope is slower than the
halved note allowed cannot be told from the recording.

## 2026-09-04 — Chart geometry chosen by ear; the noise crest stays put

Two bracketed constants went to a blind listening test, keys unread until
after the verdicts.

**Converter intra-pass placement (OQ-08).** A was the shipping normalised
`ordinal/23` placement, B the pixel-measured p. 8 chart geometry
(`MeasuredChartGeometry`). Material: eight fast resonant filter-envelope
stabs, a short chord and six PWM staccato notes; identical MIDI, controls,
seed and rate; whole-file RMS matched within 0.03 dB with no trim, one common
gain. The A/B null measured −3.2 dBc, almost all of it the free-running DCO
phase each note-on catches at a different point in the pass.

**Verdict, by ear:** very similar, B slightly better, heard as more resonant.
The plug-in and the demo renderer now select `MeasuredChartGeometry` before
preparing the engine, the way the VCF solver default is applied; the engine's
own default stays the normalised grid so the frozen fingerprints and
ordinal-gap fixtures keep testing the reference, and all three profiles
remain selectable. This is a choice between two drafting-derived placements and moves no
evidence class: neither profile is a hardware timestamp, and OQ-08's physical
capture list is untouched.

**Main NOISE level crest convention (OQ-16).** A was the shipping −11.96 dB
reading of the "4 Vp-p at TP8" adjustment re the 4.8 Vp-p self-oscillation
trim, B the six-sigma scope reading at +1.9 dB, C the bracket top at
+3.5 dB, through the comparison-only `mainNoiseLevelScale`. Material: saw +
NOISE 10, then a NOISE-only resonant sweep; deliberately not level-matched,
since level was the quantity under judgement; one common gain.

**Verdict, by ear:** hard to say, no preference. Nothing moves:
`noiseMixVolts` keeps its conservative reading inside the anchored bracket,
and the comparison switch stays for a future set with different material.

## 2026-09-03 — Correction: the de-potted original corroborates the shipped value

The entry below records the Sound Doctorin teardown as widening the resonance
compensation bracket to 0.882 and defining a coupled OQ-09/OQ-15 re-derivation.
**That conclusion was wrong, and this entry supersedes it.** Cloning the
Open80017a repository and reading Herpoel's KiCad schematic directly — R1 24k,
R2 1.5k, R3 4.7k, R25 100k, R26 1.5k, R27 4.7k, R30 47k — made the arithmetic
that settles it available.

The teardown's readings are **in-circuit**, and in-circuit ohmmetry reads low
through parallel paths. Against that topology the predicted readings are what he
saw, to better than a tenth of a kilohm:

    R1  24k  in parallel with (4.7 + 1.5 + 0.56)k = 5.27k   he read 5.1k
    R3  4.7k in parallel with (24 + 1.5)k         = 3.97k   he read 3.9k

And the pattern is not selective. Every value the two sources agree on — 68 kΩ
between the stages, 100 kΩ resonance feedback, 47 kΩ VCA load, 1.5 kΩ, 560 Ω,
and the 4.7 kΩ VCA input — is one whose parallel path is negligible; both
disagreements are in the direction a parallel path forces, and both land where
it predicts. That is the signature of a measurement artefact, not of a different
circuit.

So the teardown is not a third competing reading. It is a **second independent
original consistent with 4.7 kΩ and 24 kΩ**, which is the reading that already
ships. What it reclassifies is the sibling drawing: 10 kΩ and 47 kΩ describe the
discrete JUNO-6/60's own proportioning, not the potted hybrid's, which is exactly
what one would expect of a re-implementation.

Three consequences. The shipped 0.275116 stops being merely the conservative end
of a bracket and becomes the best-supported reading of the 106's own module. The
coupled OQ-09/OQ-15 re-derivation named below is **not** owed — the drive
coordinate is not moved by this evidence after all. And the Drawn shape stays
selectable as the sibling instrument's value, which is what it now is.

Everything the previous entry recorded as confirmed still stands: 68 kΩ, 560 Ω,
100 kΩ, the 47 kΩ VCA load, and ~250 pF settling the integrator capacitor on
240 pF with 270 pF identified as the clone's value.

Documentation only; no constant moves.

## 2026-09-03 — First measurement of an original 80017A, and why nothing moved yet

A technician's ohmmeter survey of a **de-potted original A1QH80017A**
([Sound Doctorin](https://sounddoctorin.com/synthtec/roland/juno106.htm)) is the
first measured-on-an-original evidence this project has held. Everything before
it was a factory drawing of a sibling instrument or a clone's reconstruction.

**What it confirms**, independently of the sources the model already used: 68 kΩ
between the IR3109 stages, 560 Ω shunts to ground, 100 kΩ resonance feedback
from VCF OUT with 1.5 kΩ to ground, and **47 kΩ on the VCA BA662's output** —
the same value the voice-VCA headroom was derived from on 2026-09-02, now
corroborated on a real part rather than on the JUNO-6/60 drawing alone.

**What it closes.** All four stage capacitors read ~250 pF, which is the 240 pF
the sibling schematic prints within a hand-meter's tolerance. The competing
270 pF turns out to be the Analogue Renaissance *clone's* value, not Roland's, so
it is not evidence about the original at all. `poleCapacitorFarads` stays at
240 pF and OQ-18's 64.8 kHz branch is retired.

**What it unsettles.** The resonance OTA's non-inverting leg reads 5.1 kΩ against
1.5 kΩ, not 47 kΩ, and the stage-1 series input reads 3.9 kΩ, not 10 kΩ. Those
give c = (3.9/68)·(101.5/6.6) = 0.882, three times the shipped floor and 6.9 dB
more passband compensation at full resonance. The bracket has therefore *widened*,
and for the first time its top is a measurement rather than a drawing.

**It is not adopted, for one structural reason and two evidential ones.**
Structurally, the same reading puts stage 1's gain at 68/3.9 = 17.4 where
`filterInputAttenuation` assumes 6.8, so it moves OQ-15's drive coordinate by the
same act. Changing one without the other is incoherent, and the pair has to be
re-derived together and reconciled against the anchored 6 Vp-p TP8 VCA GAIN trim
— the same trim that killed the earlier proposal to move the drive coordinate on
its own. Evidentially, it is a single in-circuit hand measurement, self-described
as "roughly", standing against two independent 900 dpi reads of the sibling
factory drawing. In-circuit ohmmetry reads low through parallel paths; the same
meter did return 68 kΩ, 100 kΩ and 47 kΩ correctly, so a nine-fold error on the
+ leg is not a simple meter artefact, but one sample is one sample.

One further caution from the same page, worth carrying: it reports that the
Service Notes' **BA662 pin numbering is wrong** for this module. That cuts both
ways — it weakens the drawing as a detail source, and it shows the author was
working against a document he already distrusted.

This is an evidence-recording entry, not a change. Nothing in the DSP moves.
The next piece of work it defines is the coupled OQ-09/OQ-15 re-derivation, which
is the highest-value item now open.

## 2026-09-03 — The resonance pair sees one difference, not two separate terms

The resonance BA662 is a single differential pair. It takes **one** tanh of the
difference of its two divided inputs: VCF IN through R5 47k / R2 1.5k on the
non-inverting side, VCF OUT through R3 100k / R1 1.5k on the inverting one
(JUNO-6 and JUNO-60 CPU BOARD p. 9, the discrete circuit the A1QH80017A
integrates). The model instead did two separate things: it multiplied the filter
input by a linear `1 + c*k` ahead of the cascade, and applied a tanh to the
feedback return inside it. That is not a constant to re-pin; it is the wrong
form, in all five solver kernels.

The restructuring is exact and small. Writing the pair's argument as the
difference it physically is,

    previous = drive - k*H*tanh((V4 - c*drive)/H)

recovers `drive*(1 + c*k) - k*V4` in the linear limit, so the two agree wherever
both terms are small, and diverge only where the nonlinearity actually bites.
`c` is the same bracketed coefficient the 2026-09-02 entry shipped; it now
multiplies the drive inside the tanh instead of ahead of it.

**The endpoint solve is untouched, by construction.** At `drive = 0` the two
forms are bit-identical, and Roland's 4.8 Vp-p / 248 Hz self-oscillation trim is
taken with no oscillator, sub or noise in the patch. So `maximumFeedback = 4.504`
and the `frequencyTrim` droop table built on it stand without re-solving, and the
suite's endpoint assertions pass unchanged.

Measured, shipping defaults at 48 kHz/4x, against the split form: silence is
bit-identical and small-signal material barely moves (-0.087 dB on an open saw
pad, -39 dBc). Two effects then compete as the signal grows, and both are
consequences of the same correction. Removing the feedforward takes level off a
loud resonant passband: -2.49 dB on a resonant pad, -1.56 dB on a stepped
resonance ramp, -0.97 dB on a full-mixer patch. Shrinking the tanh's argument
stops the loop being throttled by its own drive: +3.65 dB on a self-oscillating
chord that has an oscillator in it, which is the case the audit named -- the
model used to stop ringing where the drawn circuit keeps ringing.

This is an evidence-priority correction, not a listening verdict: the split form
is not a defensible alternative reading of the circuit, it is an approximation
that only holds at small signal. No letters were rendered and none are owed. It
does not close OQ-09, which still owns the coefficient's value.

Paired native benchmark: -0.53 %, +1.69 %, +2.72 %, +0.35 % across the four
audit scenarios -- the largest CPU cost of this pass, and one extra multiply and
subtract per node in the hot feedback path is what it buys. Full suite 15/15.
At the time, `EngineParameters::enableDifferentialResonanceInput` restored the
split bit-exactly for comparison renders. That comparison switch has since
been retired; the differential circuit solve is unconditional.

## 2026-09-02 — Resonance input compensation: off a voiced value, on to a bracket

`inputCompensationPerFeedback` was 0.2296 with no derivation behind it. Two
independent readings of the network now exist, and both put it higher.

At DC each filter stage's input node is held at zero by its own integrator, so
with the resonance OTA's transconductance written as `k` the transfer is
`V_out = (R_fb/R_in)·V_in·(1 + ck)/(1 + k)` and `gm` cancels: the slope in this
loop-gain coordinate is resistor-only.

- Roland's own **JUNO-6 (10 May 1982)** and **JUNO-60 (10 April 1983)** CPU
  BOARD p. 9 draw the discrete IR3109 + BA662 circuit the A1QH80017A
  integrates: R14 10k in, R7 68k stage-1 feedback, R5 47k + R2 1.5k from
  VCF IN, R3 100k + R1 1.5k from VCF OUT. `(10/68)·(101.5/48.5) = 0.307762`.
- The published **Open80017a** reconstruction (Thomas Herpoel, Rev 0.2,
  2024-02-28) carries R3 4.7k in, R5 68k feedback, R1 24k + R2 1.5k from
  VCF IN, R25 100k + R26 1.5k from VCF OUT. `(4.7/68)·(101.5/25.5) = 0.275116`.
  The engine's former comment transcribed this lineage correctly at 0.275.

They disagree 2.1× on the stage-1 input resistor and 2× on the non-inverting
leg, and land 12 % apart only because those errors compensate. This is
therefore **not** the situation that promoted the 47 kΩ voice-VCA load on
2026-09-02, where drawing and reconstruction agreed; two sources that bound a
magnitude without fixing it is the voiced-in-bracket class, and its own
precedent — the NOISE onset bracketed on VR32 and shipped at its floor — takes
the end that claims least. **Shipped at 0.275116.** The Roland-drawn 0.307762
and the retired 0.2296 both remain selectable through
`EngineParameters::resonanceCompensationShape`, which is not serialised.

This is an evidence-priority decision, not a listening verdict: what settles it
is that 0.2296 sits 17 % below every derivable reading, not that anything
sounded better. The remaining choice inside the bracket is a genuine by-ear
question — 0.2751 against 0.3078 is +0.88 dB on a resonant pad — and an A/B/C
set was rendered for it (A = 0.2296, B = 0.2751 shipped, C = 0.3078; key.md
written at render time and unread by design). **No letter has been chosen yet**,
so nothing here is recorded as chosen by ear. It does not close OQ-09.

Measured, shipping defaults at 48 kHz/4×, against the retired coefficient:
resonance-0 material is unchanged and silence is untouched; +0.11 dB at panel
0.10, +0.56 dB on a full-mixer patch at 0.40, +0.60 dB on 0.55 plucks, +2.75 dB
on a resonant 0.85 pad, where the extra input drive also feeds the peak and the
level change exceeds the 0.76 dB of added input gain. Stepped and swept
RESONANCE lanes differ by −9.5 to −12.7 dBc. Paired native benchmark: +0.10 %,
+0.37 %, +0.28 %, +0.65 % across the four scenarios, inside measurement noise.

The endpoint solve is untouched and does not need re-solving: the 4.8 Vp-p
self-oscillation trim renders with no oscillator, sub or noise in the patch, so
the only signal the compensation multiplies is the pinned-pulse DC that C56/C50
has already removed. A regression now renders that take through the widest pair
of readings in the bracket and requires the same limit cycle, to a tolerance
rather than to the bit.

## 2026-09-02 — Resonance CV steps at the write; the VCF/VCA lag is on p. 13

The three post-converter control slews were documented as standing "only on
whatever lag exists downstream inside the 80017a module (p. 9 prints no
values)". That is wrong on all three counts, and re-reading module board p. 13
at the scan's native resolution settles them.

- **Resonance ships changed.** IC26's C86 feeds IC22c, whose output runs to the
  card as bare wire into VR26 20KB, R107 27 kΩ and the grounded-base Tr18.
  There is no capacitor anywhere on that run, and CH2's VR21/R88/Tr15 is
  identical. That is the direct-follower topology whose 522 µs compatibility
  slews the DCO and NOISE holds already retired (2026-09-01), so resonance
  steps at its write too. The retired constant was the first revision's single
  undifferentiated `controlSlewSeconds` and never had a network behind it.
- **The voice VCA keeps its number and gains a derivation.** The VCA CV crosses
  R106 10 kΩ into C58 0.1 µF with R105 22 kΩ onward to Tr20, so C58 sees
  6.875 kΩ and the time constant is 687.5 µs — the shipped 687 µs to three
  figures. Anchored topology, derived constant, no audio change.
- **The VCF keeps its number as a bracket.** Its C61 0.1 µF sits behind VR28
  5KB (WIDTH) and R113 10 kΩ, with R110 8.2 kΩ and the R111 560 Ω positor
  onward to pin 6, so C61 sees 4.67–5.53 kΩ across the trimmer's travel:
  467–553 µs. The shipped 522 µs is inside it at about 58 % of the track. The
  trimmer's set position is unread, so the point stays voiced-in-bracket on the
  NOISE-onset precedent rather than being re-pinned to an endpoint.

Measured impact of the resonance change, shipping defaults at 48 kHz/4×: every
static-control scenario renders bit-identically (difference at the float dump's
−250 to −345 dBc floor, including a cutoff sweep, which confirms the cutoff
trajectory is untouched). It shows only while the RESONANCE control moves —
−9.2 dBc against a stepped ramp, −13.1 dBc against a slow sweep, −28.4 dBc
against a 3 Hz wobble — where each 7-bit converter step now lands hard instead
of gliding. Paired native benchmark: −0.32 %, +0.33 %, +0.59 %, +0.43 % across
the four scenarios, all inside the noise of a loaded machine.

## 2026-09-02 — Voice BA662 signal saturation

The voice VCA's signal path is now the BA662 differential pair's
`I_tail · tanh(V_d / 2V_t)` rather than a linear multiply. The pair has no
linearising diodes (Open Music Labs' reverse-engineered BA662; the BA6110
sibling does carry them and corroborates only the family's gm law), so the
shape has no free constant, and Roland's own ADJUSTMENT steps fix how hard it
is driven: on the same bank and key, s. 5 sets 4.8 Vp-p at the filter output
and s. 6 sets 6 Vp-p at the VCA output, so the drive follows from the output
side alone — 3.0 V across the load against a full-control tail of
(9.92 + 0.26 − 0.62) V / 32 kΩ = 299 µA — and the unread pin-9 divider
cancels. The one magnitude-setting value the JUNO-106 drawings do not print,
the OTA's output load, is now read from Roland's own JUNO-6 and JUNO-60
Service Notes (CPU BOARD, p. 9 in both), which draw the discrete IR3109 +
BA662 voice circuit the 80017A integrates with R42 47 kΩ on the VCA BA662's
output; the Open80017a reconstruction agrees. That gives u_trim = 0.217 and
11.06 V of headroom at the filter-output node.

This supersedes, for the signal nonlinearity only, the 2026-08-31 sentence
below that "BA662 signal nonlinearity/noise/thump and converter charge
injection remain unimplemented: available sources settle topology and nominal
time constants, not the original hybrid transfer". The sibling drawing is the
new evidence: the law was never in question, and the load is now a
Roland-drawn value of the same circuit rather than one clone's choice. The
pair's noise, its thump and the converter charge injection remain as that
entry left them. This is an evidence-priority decision under the realism/CPU
goal, not a listening verdict, and it does not close OQ-19: the 80017A's own
printed load and input network are still unread, and a TP19-against-TP8
level-swept THD capture (HD3 = −48 dBc predicted at the 4.8 Vp-p trim) would
confirm the headroom directly. The control law, VR30 null and C59 corner are
untouched, the switch-off path is bit-identical to the previous engine, the
self-oscillation anchor is untouched at the filter node, and the 4 Vp-p TP8
noise figure moves by under 0.1 dB, inside its stated crest-convention band.

Measured on the shipping path at 48 kHz/4×: a full saw+pulse+sub open-filter
voice compresses by −0.75 dB with a level-matched residual of −28.8 dBc
(whole-file on-minus-off −20.9 dBc, dominated by the gain term); a filtered
saw by −0.07 dB and −49.4 dBc (−41.1 dBc whole-file); the self-oscillation
corpus row by −0.10 dB, the pair's prediction at the trim level. A native
Apple silicon Release paired benchmark (Poly/Cubic/RK4, 256-frame blocks,
seven alternating rounds) moved median thread CPU by −0.70 % idle, +2.04 %
on six plain voices, +2.22 % on six resonant voices and +1.77 % on the
six-voice full-mixer Chorus II case, inside the +5 % budget.

## 2026-09-01 — NOISE control onset

The circuit-derived linear-above-onset NOISE level profile is now the
default. Module board p. 13 draws Tr22 (PNP, base grounded) fed from the
NOISE LEVEL hold through R115 10 kΩ and VR32 100 kΩ in series, with R114
2.2 MΩ pulling its emitter node towards −15 V, and its collector straight
into IC14's BA662 control pin. The control current is therefore zero until
the hold clears 0.6 V + Rs × 7.09 µA and linear above, with the anchored
full-level endpoint unchanged. The hold stands on the anchored +0.26 V VR34
standoff (p. 18 section 3, TP7 → IC26 → NOISE LEVEL), so the onset is
measured from there. Rs is VR32, the p. 19 section 9 NOISE LEVEL trimmer:
the notes fix its criterion (4 Vp-p at TP8) but not its position, which
follows Tr21's selected amplitude, so the onset is bracketed 0.671 V (VR32
at zero) to 1.380 V (maximum) and ships at the floor, the one position that
never overstates the deadband.

This is an evidence-priority decision under the realism/CPU goal, not a
listening verdict and not a closure of OQ-16: VR32's installed position and
Tr21's selected amplitude still await a TP8 sweep or a trimmer reading. The
BA662's input saturation of the noise is left out because its drive is
unfixed by the sources. The legacy linear-from-zero law remains available
behind the internal comparison switch.

## 2026-09-01 — Resonance onset on the VR34 standoff

The circuit-derived resonance profile now measures its junction onset from
the +0.26 V the RES CV hold already stands at, not from 0 V. Service Notes
p. 18 section 3 trims VR34 for +0.25…+0.27 V at TP7 with the D/A forced to
0 V; p. 13 injects VR34 through R127 into IC27b, whose output is TP7; p. 8
routes TP7 through IC26 to RES CV as well as VCA CV; and the p. 13 resonance
leg (IC26 ch6, C86, IC22c, VR26, R107, grounded-base Tr18) has no pull-down
to divide it. The engine already treated that standoff as anchored for the
voice VCA rail, so the onset moves from 0.6 V to 0.34 V above the hold's
zero: first loop gain at stored byte ~4 instead of ~8, about +4 dB at
Resonance 1/10, +1.3 dB at 2/10, +0.3 dB at 5/10 and nothing at 10/10. The
endpoint is the same service-trimmed self-oscillation maximum, the 0.2296
compensation is untouched, and no DSP work is added.

This is an evidence-priority correction, not a listening verdict and not a
closure of OQ-09: the standoff is the anchored service state, but the 0.6 V
junction drop above it remains the nominal prior a measured
response-versus-resonance family would replace.

## 2026-09-01 — Voice-VCA control: exact junction law replaces softplus

The voice VCA's envelope-to-gain law is now the solved emitter equation of the
traced Tr20 grounded-base stage — R106 + R105 = 32 kΩ, kT/q and the VR34
+0.26 V standoff, all already in tree — tabulated once at prepare time. The
softplus it replaces was labelled in the code as a smooth, replaceable
approximation of that same topology; the exact law shares its sub-knee
exponential tail and its full-scale point and differs only in between, where
V_be keeps rising with current: −0.2 dB at control 0.010, −2.5 dB at 0.020,
−1.6 dB at 0.050, −0.8 dB at 0.10, −0.24 dB at 0.30, −0.05 dB at 0.70, 0 at
full scale. Audibly, release tails and slow decays between about −25 and
−50 dB close one to two and a half decibels sooner; attacks cross that region
in under a millisecond and sustain levels do not move.

This is an evidence-priority shape replacement on an anchored topology, not a
listening verdict, and it does not close OQ-19. The knee stays voiced: the
reconstruction's 150 mV on the +0.26 V standoff, carried over under the stated
convention that the exact law's tail coincides with the former softplus's. That
convention is a convention, not a derivation — the other defensible placement
(emitter current equal to Vt/R at the turn-on) moves the −45 dB region by about
9 dB, several times the 2.5 dB the shape itself changes — so OQ-19's measured
gain sweep owns placement. At the time, the former softplus remained available
behind the internal comparison switch `useSoftplusVoiceVcaCompatibilityLaw`,
bit-exact. That superseded comparison implementation has since been retired.
CPU: one table index and lerp per voice per internal sample in place of the
softplus; the repo's paired A/B benchmark at the shipping Poly/Cubic/RK4
4x 48 kHz defaults read, over three runs, idle 77.65 → 78.04 ms (+0.50 %),
six-voice plain 214.24 → 213.77 ms (−0.22 %), six-voice resonant 216.65 →
216.80 ms (+0.07 %) and six-voice full-mixer Chorus II 303.97 → 304.99 ms
(+0.33 %) on the last run, every scenario inside the loaded machine's ±0.5 %
run-to-run noise.

## 2026-09-01 — µPC1252H2: noise floor adopted, nonlinearity rejected

NEC's [1983 consumer-IC data book](https://archive.org/download/bitsavers_necdataBooCircuitsforConsumerUse_42422169/1983_NEC_Integrated_Circuits_for_Consumer_Use.pdf#page=262) (µPC1252H2, p. 257) specifies the part at
Vcc/Vee ±12 V, ISET 2 mA and RIN = ROUT = 33 kΩ, and Roland's
[jack-board drawing](https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15)
installs IC5 in exactly that circuit: C12 10 µF / R36 33 kΩ in, R34 5.6 kΩ +
R35 680 Ω to −15 V for 2.006 mA, pin 8 into IC2b's 33 kΩ I/V, and +15 V
through R17 1.5 kΩ. Two of the table's rows were candidates.

Distortion is rejected. At the derived bus levels (0.3–1.7 Vrms, VCA LEVEL
−16.3..+4.7 dB) the trimmed typical THD is 0.007–0.02 %, −70 dB or better,
and Roland fits no symmetry trimmer (pin 4 is grounded through R33 47 Ω), so
the installed part sits somewhere in an untrimmed curve NEC bounds only as
"≥ 0.05 %" with no typical, sign or shape. That is no sourced magnitude, so
the stage stays linear rather than carry an invented one.

The output-noise floor ships. NV = −94 dBV typical (max −84 dBV) over
10 Hz–20 kHz is a derivable figure under the installed conditions, folded to
a white-equivalent density and added at IC2b's output ahead of the dry/wet
split, scaled by Unit Character like the resistor floors. Rendered, the term
is −109.4 dBFS on the dry leg at every VCA LEVEL byte (−93.3 dBV referred to
IC2b over the 0–24 kHz window, 8 % above the band-limited datasheet figure),
lifting the idle chorus-Off floor from −119.1 to −108.9 dBFS; through the wet
legs it lifts the default-HISS chorus-I idle floor by 0.46 dB, from −98.8 to
−98.3 dBFS. NEC publishes NV only at Av = 0 dB, so the constant
output-referred form is likely slightly high below 0 dB; that gain dependence
and the voice cards' own contribution to the dry floor stay with OQ-16.

This is an evidence-priority decision, not a listening verdict: nothing here
is audible, and no letters were rendered. The old floor remains available
behind the internal `enableCommonVcaNoise` comparison switch.

## 2026-09-01 — Sub half-wave mean on the WAVE node

Module p. 13 at 1200 dpi confirms R102 (R99 on CH2) as Tr19's (Tr16's)
collector load to the SUB LEVEL rail and D6 (D5) as the single series diode
from the R101 (R97) 27 kΩ leg into the WAVE line: the rail's current enters
the node on one half-cycle only, so the sub carries a mean equal to its own AC
amplitude. The model now adopts that unipolar shape and leaves the mean for
C56/C50 to remove; the level law stays linear in the held rail, and the node's
DC-to-AC impedance ratio is voiced at 1, the floor of its ≤ 2 bracket, inside
the already-voiced sub coordinate. Steady state is unchanged; only a SUB level
step now produces the C56/C59-shaped bump the DC-coupled leg makes. This is
explicitly distinct from the removed sub-driver amplitude asymmetry (a
fabricated 0.3 % level inequality). It is an evidence-priority decision, not
a listening verdict, and does not close OQ-15: a sub-level-versus-byte capture
at TP8 would fix the diode onset and the node loading. The former zero-mean
square remains behind the internal `enableSubHalfWaveNodeCoupling` switch.

## 2026-09-01 — Loaded MN3009 reconstruction network

Roland's [jack-board drawing](https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=15)
keeps both MN3009 outputs connected through separate 3.3 kOhm legs to the
shared 47 kOhm / 2.2 nF tap. Panasonic's
[MN3009 documentation](https://www.ka-electronics.com/images/pdf/Panasonic_BBD.pdf)
shows two continuously present output followers, separately loaded ahead of a
balance pot, and its typical Gi-RL slope around the installed 50--100 kOhm
region supports a local Thevenin estimate of about 3.7 kOhm per follower. This
is a graph-derived typical nominal, not a specified or guaranteed Rout.

The former solve treated one output as an ideal source and factorised the tap
from the following reconstruction filter. The nominal model now combines both
finite-source legs, C45/C48, R117/R110, and the first 22 kOhm / 22 kOhm
Sallen-Key section in one continuous nodal system. Tr15--Tr18 remain ideal
followers, matching the existing no-extra-parameter filter model; finite beta,
gm, junction capacitance and bias-dependent output impedance need installed
device data and are not guessed. The prepared transition still has six states
and the realtime path does no additional matrix work.

Compared directly with the former ideal-source, separable implementation, the
loaded network is about 0.36 dB darker at 5 kHz, 0.87 dB at 10 kHz and 1.04 dB
at 15 kHz. DC is normalised to the existing loaded wet coordinate because
Panasonic's insertion-gain row already uses a 100 kOhm load and no original-unit
capture fixes absolute wet level. The HISS-100 recovered-line policy was
therefore remeasured, not ear-tuned: its
fixed-seed A-weighted transfer is 0.38948--0.38953 at 176.4 kHz and
0.38937--0.38941 at 192 kHz, represented by 0.3894. OQ-04 remains open for the
installed spread, follower loading, absolute gain and a wet-only hardware
sweep.

## 2026-08-31 — I+II preserves the wet mid, not the stereo side

The first I+II product implementation reused the normal two-line anti-phase
stereo output and changed only modulation rate. An original Juno-106 owner
reported that the physical both-button result was instead conspicuously narrow,
nearly mono, with a characteristic colour. That directly falsifies the wide
continuation but does not calibrate a fractional width. The corrected mode
therefore uses the only zero-parameter narrow continuation: equal-fold the two
existing wet returns to their mid. This preserves the former path's exact mono
sum and its comb colour, removes only the unsupported side, and leaves I and II
unchanged. The old wide result remains available internally for matched A/B;
an identified-unit stereo capture is still required to establish any residual
width or a different both-button clock law.

**Evidence correction (2026-09-15):** Roland's
[original owner manual](https://cdn.roland.com/assets/media/pdf/JUNO-106_OM.pdf#page=3)
excludes simultaneous I+II on the JUNO-106. The report above therefore cannot
falsify a stock I+II transfer or establish one for calibration. The retained
narrow sound is a product choice; this correction changes no listening verdict.

## 2026-08-31 — NOISE OTA drives C41

Roland's [module-board drawing](https://www.synfo.nl/servicemanuals/Roland/ROLAND_JUNO-106_SERVICE_NOTES_1st.pdf#page=13)
settles the order of one existing circuit: Tr21 crosses C42 into the BA662
level OTA, and C41/R79 loads that OTA's output. The former model ran both poles
at full level and multiplied the scanned NOISE hold afterwards in every voice.
That is equivalent at a fixed level, but not during a move: it kept C41 fully
excited behind Noise zero and exposed that unrelated stored charge when the
control rose.

The scanned level now drives the existing C41 state. C42 and the noise source
continue running while muted, C41 discharges and refills through its existing
4822.877 Hz pole, and no new pole, reset, click, leakage or BA662 transfer is
invented. The post-C41 path remains as an internal comparison switch. In a
matched eight-transition A/B, the difference is −17.5 dBc peak and −54.2 dBc
RMS, both referenced to the legacy take's whole-take RMS; the settled spectrum
and gain are unchanged. On coarse HQ-off grids below about 19.3 kHz internal,
the physical 33 us memory is shorter than one sample and the existing bilinear
C41 pole is negative; those grids retain the qualified fixed-level filter but
apply its level afterwards, avoiding a nonphysical alternating mute tail. A
native Apple M1 Max Release benchmark at 48 kHz/4×
(256-frame blocks, 1024 timed blocks, 13 alternating repetitions,
Poly/Cubic/RK4) changed median thread CPU by less than 1% in both the idle and
six-noise-voice cases, negligible against the standing CPU budget.

## 2026-08-31 — Pulse-Off WAVE node and evidence boundaries

The service drawings settle one previously provisional behavior: Pulse Off's
−0.8 V control pins the MC5534A comparator high, but does not disconnect its
output from the fixed WAVE node. The model now leaves that constant level on
the node and lets the existing C56/C50 coupling state reject its DC. Startup
primes the capacitor to the settled pulse mean so a restored patch does not
manufacture a power-on thump. The former hard gate remains only as an internal
A/B switch; the matched comparison measures −16.2 dBc diff RMS and +6.2 dBc
diff peak around the off/on transitions. Exact installed node level, loading
and residual switching waveform remain OQ-15/OQ-11.

The same evidence pass corrected the MN3009 noise claim below. Panasonic's
0.15/0.20 mVrms figures are conflicting *maximum* rows at the part output under
fixed test conditions. The former 59.716 uVrms inference combines an input
swing with a maximum-output S/N figure and is invalid. HISS 100% and the
29.858% default retain their numerical values as explicit product/session
policy, while regressions now test the fixed-condition raw-node upper bound
separately from the recovered wet-line normalization.

A repeatable local Roland Cloud JUNO-106 v2.0.2 comparison found median chorus
rates of 0.542613 Hz (estimator range 0.542609–0.542617) and 0.880013 Hz
(0.880011–0.880016) across 48/96 kHz captures and analysis windows. Their median
1.62181 ratio is within 0.103% of the schematic-derived 1.6234799 ratio,
corroborating the topology, but the absolute rates are about 2% slower and the
model is not an original-unit measurement; production constants therefore stay
unchanged. The reference exposes no I+II state and the authorization-limited
run could not identify delay endpoints.

BA662 signal nonlinearity/noise/thump and converter charge injection remain
unimplemented: available sources settle topology and nominal time constants,
not the original hybrid transfer or installed transient magnitude. A bypassed
A/B of guessed coloration would show only that the guess is audible.

After adding comparator/C56 tracking to idle fast-mode cards, the native
48 kHz/4× paired benchmark still measures the shipped Poly/Cubic/RK4 path at
3.115× Exact/Merson on the six-voice full-mixer Chorus-II case and 11.458×
while idle (about 67.9% and 91.3% less CPU). The fidelity correction therefore
retains the standing greater-than-10% CPU-saving acceptance floor.

## 2026-08-29 — C14 voltage coefficient withdrawn from the default

The optional C14 capacitance modulation remains available to the isolated
comparison renderer but no longer ships enabled. Its `0.15` coefficient had no
installed-part measurement, and the implementation drove it from the complete
bus voltage rather than the voltage across C14. More importantly, current
[aluminum-electrolytic manufacturer guidance](https://www.chemi-con.co.jp/en/faq/detail.php?id=alBiasVoltageChara)
states that voltage bias does not change this capacitor class's capacitance.
That general guidance is not a measurement of Roland's 1980s 10 uF non-polar
part under AC, so it does not prove the real distortion is zero; it does make
removing the guessed law the evidence-conservative default. OQ-21 remains open
for a level-swept transfer/THD or direct voltage-across-C14 capacitance
measurement, plus a switching capture. The internal comparison flag is not
serialized, so this correction also changes restored sessions at nonzero Unit
Character; preserving an unsupported default would be the less faithful
compatibility choice.

## 2026-08-28 — Fidelity-first quality default

New instances now request the deepest 4× QUALITY rung. The DCO passes the
project's numerical gates at every rung, but the BBD and VCF domains pass their
absolute gates only at 4× for common host rates; keeping 1× as the default was
therefore a CPU-first product choice at odds with the fidelity goal. Existing
sessions retain their stored choice, 1× and 2× remain available, and the
request is still capped against the host rate, so sufficiently high-rate hosts
do no redundant work.

## 2026-08-28 — Resonance control law

The circuit-derived linear-above-junction profile is now the default. The
module drawing traces the resonance CV through a grounded-base stage directly
into the BA662 control input, whose transconductance is linear in control
current; that is stronger physical evidence than the legacy quadratic-then-
linear compatibility voicing. Both retain the same service-calibrated maximum,
input compensation and self-oscillation correction, so this changes only the
intermediate slider response and adds no DSP work.

This is an evidence-priority decision under the realism/CPU goal, not a
listening verdict and not a closure of OQ-09: the 0.6 V junction onset and
0.2296 compensation coefficient still await a measured response family. The
legacy voiced curve remains available behind the internal comparison switch.

## 2026-08-28 — MN3009 transfer and default floor (noise rationale superseded)

The chorus write transfer now distinguishes the MN3009's guaranteed input-swing
limit from its typical distortion curve. It retains the existing 2.924 V rail,
fits 0.3% THD at 0.78 Vrms and approximately 2% at 2.0 Vrms, and remains below
the 2.5% guarantee at 1.5 Vrms. The prepared curve and slope changed, but the
realtime path is still the same 512-interval Hermite lookup with the same cost.

This revision initially treated 29.858% as a 59.716 uVrms inference from the
1.5 Vrms input-swing and 88 dB maximum-output S/N rows. The 2026-08-31 audit
above found those measurands incompatible and supersedes that rationale. HISS
100% and the default keep their numerical values only as explicit product and
session-compatibility policy; OQ-03 remains open for an identified, calibrated
instrument's absolute PSD.

A native Release benchmark against the pre-change tree measured the worst 1x
scenario at +0.4% CPU (the others ranged from -0.04% to +0.2%), comfortably
inside the goal's +20% ceiling.

## 2026-08-23 — VCF solver ladder

`VCF Solver` descends Max / High / Normal — Merson ×2, RK4 ×2, RK4 ×1, so
10/8/4 right-hand-side evaluations — every rung on the same seven control
nodes, so no rung moves a control node or a hold trajectory. The default
rung's error against an independent 96-substep reference is −162.551 dB
(4.2e-8 V peak).

**Verdict, by ear:** a blind four-letter set returned no audible difference
between rungs, so instances ship on **Normal**, roughly half the filter's CPU.
`EngineParameters` stays on Merson as the reference kernel that every frozen
fingerprint tests.

## 2026-08-24 — CPU defaults

The `Poly` tanh kernel and `Cubic` Fast Early form, plus the freewheel wake
that lets silent voice cards and a settled, switched-off chorus skip work.
Numerical evidence: a six-voice chord nulls at −89 dB against `Exact`;
self-oscillation anchors are identical to six decimals in amplitude and
0.003 cents in pitch. Sample nulls on resonant material decorrelate by phase
drift and are judged by anchor, as the earlier solver pass established.

The default flip and the freewheel wake are an audible-impact question the
measurements cannot close, so a four-take A/B set was rendered — A the
shipping configuration, B the new defaults; retrigger-after-silence, resonant
lead, self-oscillation, chorus engage; RMS-matched within 0.001 dB, no trims —
with its `key.md` unread by design.

**Verdict, by ear:** the player could not tell A from B on any take, so the
new defaults stand. Chosen by ear, not settled by a measurement.
`VCF Tanh = Exact` remains the one-menu revert.

## 2026-09-17 — Chorus Mode I timing (OQ-01)

The sweep *law* is derived rather than borrowed: the p. 15 oscillator
charges C53 at Tr19's fixed current against a threshold the TP4 triangle
sets, so the delay is linear in the LFO and the trajectory is the circuit's
own. What the derivation does not fix is where the sweep sits: a conditional
calculation gives half-depth 1.72–1.94 ms and centre 2.79–3.43 ms from
assumed current, saturation, junction drops and reset dead time, not
installed-part tolerance bounds. Three candidates were each defensible on
their own evidence, so the direction was a listening decision, not a fit.
They were rendered as a level-matched A/B/C set — one chord of saw plus
pulse through chorus I at Unit Character 1, whole-file RMS matched to A
(B +0.419 dB, C +0.284 dB), the key unread until after the choice:

- **A** the shipping engine: the designator-faithful clone's scope reading,
  3.9 ms centre, ±2.5 ms, at the schematic's derived 0.5533 Hz; outside
  the conditional interval on both counts.
- **B** `ChorusTimingProfile::A11Spectral`: identified unit #439522's
  spectral fit, 3.3803 ms, ±1.7618 ms, 0.51593 Hz; inside the interval.
- **C** `ChorusTimingProfile::A11ClickTiming`: the same unit read from its
  clock-click series, 3.30 ms, ±2.13 ms, 0.514 Hz; depth about 10 % above
  the interval.

**Verdict, by ear:** the owner chose a point between the three, weighted
towards B, recorded as the 1:2:1 mean of A, B and C with B counted twice:
3.49 ms centre, ±2.04 ms, 0.5248 Hz. It ships as
`ChorusTimingProfile::OwnerBlend`, selected by the product profile; the
engine default stays on A as the reference configuration the frozen
fingerprints test. This is a compromise chosen by ear between two
estimators of one unit and a clone's reading. It is not a measurement of
any unit, and it does not make B's or C's coordinates measured facts of
the installed delay. Mode II is unchanged; an identified original-unit
capture of Mode II remains open.

**Correction to candidate C's provenance (2026-09-22):** only C's 0.514 Hz
rate is #439522's. Its 3.30 ms centre and ±2.13 ms swing entered KR-106 on
2026-04-10
([3b4a006](https://github.com/kayrockscreenprinting/ultramaster_kr106/commit/3b4a0063693a8aef1ba59c1210a772c6f5884c27))
as "measured directly from hardware click timing" with no unit named, in the
same commit that set Chorus I's rate to 0.393 Hz, "verified J6". When the rate
became "lfrancis J106" on 04-24
([fc5051e](https://github.com/kayrockscreenprinting/ultramaster_kr106/commit/fc5051e23d40f1ae1bf0f6f9ceb6b625f222afdd)),
the click coordinates were left as they were. They are therefore
unattributed, probably Juno-6 sibling data, and not a second reading of this
unit. The verdict stands as chosen by ear; C was simply a sibling-class
candidate rather than an estimator of #439522.

## 2026-10-15 — Firmware, controller and timing corrections

The working A/B set compared A, the unchanged shipping baseline, with B,
the proposed fixes: HOLD edge handling (including the approved original-ROM
coalescing correction), transposed local-note release, direct-engine
velocity-zero release, controller preservation across timing changes and
All Sound Off, continuous chorus clock-event timing, and sub-divider storage
completion across sample boundaries. Individual builds isolated each fix;
the ensemble pair compared the combined candidate.

**Verdict:** the owner explicitly approved all fixes and candidate changes
and requested their implementation and merge to main. This licenses these
corrections and their product selection. No separate by-ear ranking or claim
of seven audible timbral improvements was supplied; the chorus and sub
corrections remain small numerical changes. The working recordings stay
frozen as the original comparison evidence.

## 2026-10-15 — Audible numerical corrections, second pass

The new comparison starts from shipping `15a784c`, after the earlier approved
firmware/controller fixes. Research found three supported remaining numerical
gaps: clipped/fractional Tr19 switch reconstruction in the coupled WAVE/SUB
network, coarse-grid chorus support, and the VCF's premature open-filter pole
limit. The product selects signed reconstruction of the two physical mixer
states, a shared chorus/IC6 FIR stage, and a shared VCF/C59/VCA FIR stage.
Circuit values, physical clock rates and the established latency report stay
fixed. The local filter stage increases fixed per-instance storage and CPU;
its uncalibrated rail-energy proxy inherits 24 parent samples of input delay.

**Selection:** engineering implementation under the owner's request to find
and implement supported audible improvements. Independent circuit references,
control/noise chronology, lifecycle and disabled-path comparisons qualify the
numerical changes. This is not a new hardware calibration or a by-ear verdict.
The existing shared-clock Unison model supplies no basis for independent DCO
detuning, so none was added.

`RenderAudibleRealism.cpp` defines seven fresh auditions of these three
mechanisms: two mixer scores, two chorus scores, two filter scores, and one
combined Unison phrase. A is the unchanged shipping build; B changes only the
named mechanism in the first six pairs and all three in the last pair.
Identical events, controls and seeds feed the actual product path. Raw output
and whole-file stereo-RMS-matched pairs remain outside the repository, with
their own provenance manifest and separate `key.md`, unread by design for
listening. No user preference between the letters has been recorded. Earlier
audio evidence remains frozen.

## 2026-10-16 — CPU pass: shared noise factors and a circuit-rate selector

The owner asked for a 50–70% CPU reduction, sacrificing audio quality only
where necessary, with a lettered comparison and an explanation of the
tradeoff, or a rear-panel quality control, wherever quality changes.
Profiling the Rack product workload (48 kHz / 1×, 64-frame blocks, six
voices) put most of the 15 October cost in the voice-filter island's local
steps, its per-step collector-noise covariance, the Gaussian generator and
the idle cards' continuous island solves.

**Selection, every configuration:** delegated engineering selection of
statistically transparent arithmetic. The island factors its collector-noise
covariance at the first local interval of each internal sample and reuses
that factor for the sample's remaining intervals, with no draw skipped; the
device-noise generator is an exact ziggurat sampler with Marsaglia's tail;
the covariance doubling exploits symmetry; the voice FIR's dot products use
four partial sums; island control interpolation reads per-grid tables; and
the junction-temperature RK4 multiplies by reciprocals. No circuit value,
noise density or control law changed. Paired with identical draws, the
shared factor moves the isolated collector noise by under 0.0001 dB with a
signed residual 82 dB below it; the four-sum reordering stays under 1e-15 of
the term magnitude. Renders are no longer sample-identical to `0e56818`:
five product takes moved by at most 0.04 dB in any band, with residuals of
−66 to −80 dBc, and free self-oscillation decorrelates in phase (−33 dBc).

**Added, not selected here:** `CircuitRate::Normal` halves both rate
islands' local factors and rests idle physical cards' islands while their
filter and C59 track the internal grid. Its cost is local Nyquist margin: at
48 kHz the open-filter pole cap is 43.2 kHz instead of 86.4 kHz, and
nonlinear products above its 48 kHz local Nyquist (96 kHz at Max) fold
back rather than being removed. On the same takes Normal
measured −42 to −46 dBc against `0e56818`, within 0.02 dB below 8 kHz and
+0.15 to +0.33 dB at 14–20 kHz. A frozen rest was rejected: holding an idle
card's filter left a low-band step about 45 dB below the note when a
self-oscillating card woke; tracking the filter keeps that excess 67–71 dB
down. The engine and plug-in keep Max; the Rack Extension's default is
recorded in its own repository. On one Linux cloud vCPU Max saved 27–32% and
Normal 51–69% of the 15 October product cost for one to six held voices.

A lettered set rendered through the Rack product path (A the shipping
`0e56818`, two candidates) was sent to the owner with its key outside the
repository; the verdict follows below.

## 2026-10-16 — Circuit Rate listening verdict

**Decided:** whether the Rack Extension ships CIRCUIT RATE at Normal or Max,
and whether the transparent changes common to both are acceptable.

**Letters:** five takes rendered through `RackProductConfiguration` with
identical notes, seeds and controls, level-matched on whole-file stereo RMS
(trims within 0.005 dB):

- A: the shipping `0e56818`.
- B: the CPU pass at Max.
- C: the same at Normal.

They covered an open bright chord, resonant sweeps, a staccato line with
idle gaps, a chorus pad and self-oscillation.

**Verdict, by ear:** the owner heard no difference between A, B and C. The
owner also gave a direction: ship decent sound with usable performance by
default, and let users buy more quality with CPU. That licenses keeping
Normal as the Rack default, with Max on the rear panel, and keeping the
transparent changes. The standing preference for the more complete model
when listening is inconclusive is met by Max staying available and remaining
the engine and plug-in default; the owner's explicit direction decides the
Rack default. This is a listening choice, not a measurement. The measured
Normal differences recorded above remain the known cost.

## 2026-10-16 — Idle chorus hiss in hosts that skip silence

The owner observed that the real unit hisses whenever its chorus is engaged,
with no note playing, and asked for that to be modelled. The engine already
does: its chorus hiss is calibrated against #439522's idle floors
(`IdleFloor439522`). The Rack adapter, however, stopped rendering 0.2 s after
the last voice, which silenced it.

**Selection:** an owner direction implemented as an adapter correction with
a supporting engine call, not a new calibration. With no voice sounding, the
summed voice bus is exactly zero, so `processHoldingIdleCards()` renders the
shared output path unchanged while the silent cards hold their state, as they
already did across the adapter's skipped callbacks. A paired test shows its
output bit-identical to `process()` in all four chorus modes at both circuit
rates. The Rack renders it while the chorus is engaged, its hiss is above
zero and an output is cabled; otherwise the instrument sleeps after the usual
tail, as before. That idle rendering is CPU the sleeping adapter did not
spend, about a fifth of its one-note cost at Normal (the Rack's CPU
evidence records the measurement); Chorus Off or hiss at zero restores the
sleep. The plug-in renders every callback and is unchanged.

## 2026-10-28 — Untrimmed jack-board parts and the full wet-switch law

The owner asked for five grounded circuit improvements that make YouKnow
more analog and authentic, then approved merging them to main as 1.4.0.
**Selection:** delegated engineering choices from the Service Notes' p. 15
jack-board drawing and p. 12 parts legend, not listening verdicts; no A–Z
test was run, because each mechanism has one derivable form. All five are
`ProductHardwareRealismProfile` flags, off in the raw reference.

1. **Each chorus line's own clock current source**
   (`enableChorusClockSourceSpread`). Tr19 (R123/R124/R125) clocks IC9 and
   Tr24 (R136/R137/R138) IC11; delay is inverse to that current, so each
   line's centre and sweep scale by its own drawn current, split about the
   pair's mean so the selected timing (OQ-01) keeps its centre.
2. **IC2a's inverter ratio** (`enableChorusInverterSpread`). Line B's
   triangle is TP4 inverted at R9/R10, so its sweep differs from line A's
   by the drawn ratio.
3. **The full 2SK30A channel law** (`enableChorusLargeSignalWetSwitch`).
   The existing Idss/Vp prior and D4/D5 gate rule now carry the whole wet
   signal into R72/R74's virtual earth instead of only its incremental
   conductance. Settled on, the output moves by −98 dB; the audible change
   is only during mute and unmute, where the pinned gate passes the two
   halves of the wave unequally. This is not the wet-mute distortion
   removed on review earlier, which was a heuristic about 44 dB too strong;
   this one is the existing channel prior's own large-signal solution.
4. **IC6's per-output legs** (`enableOutputSummerLegSpread`). R70/R71/R72
   and R67/R73/R74 give each output its own dry and wet gain; the settled
   bypass applies the same dry legs. The dry level belongs to the preset
   trims and the wet level is a normalised policy (OQ-04), so each pair is
   split about its geometric mean, as the MN3009 insertion offset is. The
   first cut drew the absolute legs, which lowered this unit's stereo
   level by 0.16 dB and moved B51 Direct just outside `YouKnow.PresetLevels`'
   ±1 dB band; split, a dry signal's stereo level moves by 0.004 dB, so
   the stored trims stand.
5. **The HPF Boost leg's R18/R19/R24** (`enableHighPassBoostSpread`), in
   the literal network: the shelf height and C6's corner.

Items 1, 2, 4 and 5 draw R20J (±5 %) parts inside the 3 % class the voice
cards already use for untrimmed legs, scaled by Unit Character. That class
is a voiced point inside an anchored bound, and the fixed per-designator
draws are one representative unit, not a measured population. At Unit
Character 100 % they give line delays 3.6 % apart, 1.3 % more sweep on
line B, the right output 0.35 dB (dry) and 0.21 dB (wet) below the left,
and a 0.05 dB lower Boost shelf. Capacitors print no tolerance class and
stay nominal. Unit Character 0 restores every nominal part bit for bit.

Rejected in the same search as negligible or ungrounded: voice-bus and
IC6 amplifier noise (12–17 dB under IC5's −94 dBV floor), µPC1252H2
offsets, clock temperature coefficients, R128/R129 threshold tolerance
(under 0.1 %), per-line post-BBD filter tolerances (they would split the
shared support chain) and VR3's load offset (cassette interface only).

## 2026-10-28 — The sub switch's measured storage time

The owner asked for five grounded circuit improvements that make YouKnow
more analog and authentic. Measured against hash-identified recordings of
Juno-106 #439522, only one held up, and the owner chose to ship it on its
own as 1.4.1. **Selection:** a choice on the measurement, made on a decision
card. A/B previews were supplied: A was main `c4fee77`, B the same build with
the flag on, RMS-matched with trims under 0.01 dB. No listening verdict is
recorded.

- **Tr19 storage time 5.82 µs** (`useMeasuredSubStorageSkew`) replaces the
  borrowed 0.2 µs 2N3904/2N2222A class figure in the product. The raw
  reference keeps 0.2 µs.
  - Three sub-only takes, on the unit's original DCOs and sub switch, give
    5.55–5.87 µs.
  - At 192 kHz, 290 harmonics from 1 to 35 kHz follow a pure delay to
    0.036 dB, and the edges give 5.77 µs.
  - The same analysis recovers the engine's own 0.2 µs from a render.
  - The sub's even harmonics rise by 29 dB, to about −70 dBc at the 16′
    bottom key and −28 dBc at the 4′ top. Level is unchanged.
  - The value is one unit's Tr19, measured at one pitch.

Withdrawn in the same search: **the firmware loop period.** One clean take
implied 4.3102 ms per pass, against the chart's 4.2 ms. But the ROM's own
path, with its converter interrupt, gives 4.22–4.24 ms. Factory-bank takes of
the same unit imply 4.19–4.34 ms and disagree by more than their errors. A
fixed figure would fit one take, and a mean would be a fitted constant, so the
engine keeps the chart. Ten further candidates either matched the engine or
could not be pinned on original circuitry. The record is in
[the research note](research/realism-research-2026-10-28.md).

## 2026-10-30 — Collector shot-noise factor every fourth internal sample

The owner asked for lower CPU for typical use without audible impact. Five
bit-identical changes shipped first; this one is not bit-identical.
**Selection:** the project's standing rule that a listening candidate wins
over the baseline unless the owner objects, offered on a decision card with
A/B pairs. The owner then chose to ship it as its own commit on that card
(2026-10-30); no listening verdict is recorded.

- A was main after the bit-identical CPU commits; B rebuilds the voice
  island's collector shot-noise covariance factor on the first local interval
  of every fourth internal sample instead of every one, and reuses it in
  between. Every interval still draws its own innovation; no draw moves.
- The pairs were B77 and B87, the two presets that diverge most, and A11, a
  typical one, on the null-test phrase. Whole-file RMS differed by under
  0.03 dB, so no trim was applied.
- Over all 144 presets the paired residual is a median −123 dB re signal and
  131 presets sit below −60 dB. The self-oscillating presets take a different
  noise path at the same level: B77 −8 dB, B87 −24 dB re signal.
- `YouKnow.OtaShotNoise` keeps its statistical bound on the shared factor:
  collector-noise power within 0.0001 dB and a paired residual of −79 to
  −87 dB against per-interval factoring, where every-sample sharing gave −80
  to −86 dB.
- Six held voices take about 6 % fewer instructions (Clang, Rack flags);
  resting cards do not use the factor, so idle is unchanged.

This licenses the reuse cadence, a numerical choice. It does not change the
collector-noise law or its density.

## 2026-10-30 — The original chorus board's bank evidence: sweep and hiss

The owner asked for more authenticity and realism at similar CPU. A paired
comparison of the product against all sixteen April 2026 factory-bank
captures of #439522 (original chorus board, one recording gain) found three
chorus departures that the measurements settle, so they ship on measurement,
not by ear. Each estimator runs on the capture and on the engine's own render
of the same MIDI, so estimator bias cancels pair by pair.

- **Sweep depth.** The A11 estimator, free in rate, converges on 16 patch
  pairs (modes I and II): the hardware sweep reads 0.216 ms deeper than the
  A11-only fit (s.e. 0.038); centre and both rates agree within 0.035 ms and
  0.003 Hz, which also confirms the derived II/I rate ratio. Rerun on the
  candidate: residual +0.018 ms (s.e. 0.045). `HardwareEvidence` now uses
  ±1.978 ms; `A11Spectral` keeps the single-patch fit.
- **Mode II hiss level.** The clone-reported +3.95 dB Mode II lift is absent
  on this board: A-weighted idle floors read −82.50 dBFS (19 mode-I patches)
  and −82.46 dBFS (5 mode-II). The engine had them 3.93 dB apart; the
  candidate reads them 0.18 dB apart.
- **Hiss follows each line's clock.** In the gaps between notes the 2–16 kHz
  hiss swings with the sweep, the channels in antiphase: L−R half-swing
  12.41 dB (mode I, 12 patches) and 12.33 dB (mode II, 2), against 4.3 dB
  from the engine's per-event iid draw. Per-event variance now scales as
  clock^−1.44, the exponent that reproduces the swing through this engine;
  candidate 12.36/12.33 dB. The sweep-averaged power, and so the HISS
  calibration, is unchanged (idle −89.62 → −89.65 dBFS A-weighted).
  Exponent 1 (storage time alone) gives about 10 dB, so 1.44 is an
  effective law for this board, not an identified split between storage
  and transfer noise.

The three estimators are committed as
[`Tools/AnalyzeChorusBankEvidence.py`](../Tools/AnalyzeChorusBankEvidence.py) (`sweep`, `hiss`), with
the protocol at its head; on 1.4.5 the sweep reads −0.025 ms (s.e. 0.060, 17 pairs).
A per-fix preview set (A = 1.4.2, B = candidate, C = the capture at the
recording-gain offset) was rendered for three patches and not committed.
Settled callgrind with Rack flags: idle +1.3 %, six voices +0.8 %
instructions. This licenses the three selections for `HardwareEvidence`; it
does not identify absolute MN3009 delay, the noise PSD law (OQ-03) or any
other unit. The engine's idle hiss against each patch's own C4 note still
reads about 2 dB under the hardware in mode I; that is left open.

## 2026-10-30 — Re-pin the chorus hiss level to the bank captures

The owner asked to keep improving the instruments; this closes the idle-hiss
gap the 1.4.3 entry left open. Selected on measurement, under the owner's
2026-09-22 choice to match the captured hiss level and the 2026-09-28 choice
of the A-weighted measure; no listening verdict is recorded.

- **What drifted.** ×2.37 read +0.03 dB on 2026-09-28 (seven Mode I
  patches); later circuit changes deliberately kept the scalar rather than
  absorb their attenuation. By 1.4.3 the same measure, idle A-weighted
  minus each patch's own C4 note, read −2.35 dB over all sixteen banks
  (19 Mode I patches, s.d. 2.5 dB) and −2.40 dB in Mode II (5, s.d. 1.4 dB);
  the absolute idle floors at the bank's 4.55 dB recording gain agreed
  (−2.48 dB).
- **Level, not shape.** After removing the dry floor, the deficit is
  2.0–3.7 dB in every octave from 250 Hz to 16 kHz, so a level scalar is the
  right correction. Below 250 Hz the hardware's chorus-on excess is not
  hiss and is left alone.
- **Selection.** ×3.11 (×2.37 · 10^(2.36/20)). Re-rendered over all sixteen
  banks: −0.15 dB (Mode I) and −0.10 dB (Mode II); the antiphase hiss
  swing reads 12.57/12.53 dB against the capture's 12.41/12.33.

This re-pins one unit's captured level; it is not a typical MN3009 noise
voltage. The policy of not silently refitting the scalar stands: this
re-pin is recorded, and the next drift is again measured, not absorbed.

## 2026-10-30 — The chorus clock's feedthrough thump

Same round, same captures. With the chorus on, #439522's idle output holds
low-frequency energy the engine had none of: 55–60 dB above it below 10 Hz,
8 dB more in Mode II. In the time domain it is a thump at every sweep
turnaround (17 of 19 tail-free Mode I idle windows): a first lobe always
negative, peaking 20 ms after onset, in the channel whose clock is at its
fastest, with −0.07 of it in the other channel; Mode II's lobe is 1.63×
Mode I's. Selected on measurement; no listening verdict is recorded.

- **Mechanism.** Each MN3009's output level proportional to its clock
  frequency (clock feedthrough), coupled to the mixer by C28/C25. Because
  f = cellPairs / delay, the slope of f jumps ((c + s)/(c − s))² ≈ 14.6×
  more at the fast turnaround than the slow one, which gives the −0.07
  other-channel ratio and the sign, and it scales with the LFO rate, which
  gives Mode II at the 1.62 rate ratio. A level following the delay (dark
  current) would thump equally at both turnarounds and is rejected.
- **Coefficient.** One number, fitted to Mode I's idle floor at 30–100 Hz
  (55–65 Hz excluded), where neither the board's coupling nor the
  recording chain's high-pass shapes it. Before the refit the trial already
  matched the capture's shape within 1–4 dB from 16 to 350 Hz; Mode II then
  reads 0.6 dB under the capture there without being fitted (scaled from the
  sixteen-bank trial; the eight A banks re-rendered at the final value read
  Mode I +0.16 dB, Mode II 1.58 dB under). All sixteen banks through
  [`Tools/AnalyzeChorusBankEvidence.py`](../Tools/AnalyzeChorusBankEvidence.py) `thump` on 1.4.5:
  Mode I −0.03 dB, Mode II +0.54 dB, hardware minus engine. Below 20 Hz
  the capture falls under the engine by the recording chain's high-pass,
  which also makes the captured lobe sharper than the engine's.
- `Chorus::clockFeedthroughPerHz` is an effective coefficient in wet-line
  units per hertz. The microscopic source (gate-to-output charge per
  transfer, the follower's bias) is not identified. The 120 Hz component
  the captures also carry with the chorus on is not modelled.

## 2026-11-11 — The chorus lines' measured balance

The owner asked for another realism round. A review of every stage's derived
constants found none to correct
([stage review](research/stage-review-2026-11-11.md)); the same sixteen
factory-bank captures of #439522 show one more chorus departure a
measurement settles. Selected on measurement; no listening verdict is
recorded.

- **Finding.** Single notes' level, 0.15–0.95 s after each onset, left minus
  right, per patch: with the chorus off the capture reads −0.709 dB (64
  patches, s.e. 0.007; the recording chain and the dry path), mode I −0.916
  (39 patches) and mode II −1.060 (23). The original board therefore moves
  the image −0.21 and −0.35 dB when the chorus comes on. 1.4.6 moved it
  +1.02 and +0.79 dB: hardware minus engine −1.20 dB (s.e. 0.09, both
  modes). The on-minus-off difference cancels the recording chain's own
  imbalance. The summed level with the chorus on already agreed within
  0.1 dB of its chorus-off agreement.
- **Cause.** The fixed-seed MN3009 insertion-gain draw (2026-10-28, a voiced
  point inside Panasonic's ±4 dB row) lands near its extreme: line A
  1.56 dB over line B.
- **Second estimator.** Each channel carries dry plus delayed wet, so a
  steady harmonic's envelope swings between |1 + r| and |1 − r| as the delay
  sweeps and its depth gives the wet/dry ratio r directly. Over mode I
  patches with steady harmonics, 0.8–3.15 kHz in three bands, the capture's
  depth reads left over right +0.33, +0.21 and +0.26 dB; 1.4.6 read −1.45,
  −1.29 and −1.07 dB.
- **Selection.** `Chorus::measuredLineInsertionGainOffsetDb` = −0.25 dB
  (line A under line B) at Unit Character 1, in place of the draw, by
  `useMeasuredChorusLineBalance` (product on, raw off). All sixteen banks
  re-rendered: the shift reads −0.13 (I) and −0.30 dB (II), hardware minus
  engine −0.06 dB (s.e. 0.08); comb depth left over right +0.16, +0.33 and
  +0.43 dB, and each channel's depth within 0.2 dB of the capture's, from
  0.6–0.9 dB apart. The value that zeroes the level residual alone is
  −0.35 dB (s.e. 0.14); −0.25 sits inside both estimators and was not
  refined further.
- **Limits.** One unit. The captures cannot split the two MN3009s from IC6's
  wet summing legs, whose tolerance draws stay, so the figure is the lines'
  offset given those legs; it does not identify either part. The Borish
  replacement voice cards are ahead of the chorus and common to both
  channels. Estimators: [`Tools/AnalyzeChorusBankEvidence.py`](../Tools/AnalyzeChorusBankEvidence.py)
  `balance` and `comb`.
- A/B set for the owner (A = 1.4.6, B = 1.4.7), not committed.

## 2026-11-14 — Coupled source-mixer upper resistance prior (OQ-15)

The owner chose B by ear in a blind A/B comparison of the two positive
source-resistance roots admitted by the coupled WAVE/SUB/D6/C56 mixer's settled
50 % SUB calibration quadratic (`Source/DSP/YouKnowCoupledMixer.h`).

- **Question (`OQ-15`).** Under the reconstructed 80017A hybrid input load
  (4.7 kΩ ∥ 25.5 kΩ ≈ 3,968.54 Ω, pin-to-core gain 68 kΩ / 4.7 kΩ), the
  measured 8.896 V SUB-only resistor/junction span (`YouKnowSubLevel.h`), and
  the voiced full-SUB balance (0.738 oscillator drive, 0.857 pulse balance,
  0.6 V diode drop, grounded Tr19 collector), the quadratic
  `a · Rs² + b · Rs + constant = 0` has two positive roots that preserve the
  identical isolated SUB-only endpoints and slider law while differing in how
  strongly a conducting D6 loads a moving saw/pulse WAVE source.
- **Candidates.**
  - **A** (`1.4.8` product baseline, `CoupledSubMixer::SourcePrior::LowerRoot`):
    `Rs = 4,978.4216 Ω`, `sourceScale = 0.0623`,
    `diodeReferenceAmps = 139.8892 µA`.
  - **B** (candidate, `CoupledSubMixer::SourcePrior::UpperRoot`):
    `Rs = 95,657.8617 Ω`, `sourceScale = 0.6941`,
    `diodeReferenceAmps = 81.0688 µA`.
- **Listening protocol.** 48 kHz, 24-bit PCM stereo, 9.20 s (441,600 frames
  after a 3.0 s cold preroll), `Original` timing, `CircuitRate::Max`
  (`PolyZoned` / `Cubic` / `Rk4Single`), 8′ Saw + 58 % manual PWM Pulse + 90 %
  Sub (`cutoff = 0.92`, `resonance = 0.12`, `envDepth = 0.18`, `HPF = 1`,
  `Chorus = Off`): octave bass strokes (`C2`–`C3`–`G2`–`B♭2`–`C2`) followed by
  a six-voice chord (`C2`–`C3`–`G3`–`C4`–`E4`–`B4`). Raw whole-file stereo RMS
  read −29.1781 dBFS (A) and −30.4390 dBFS (B); whole-file stereo RMS was
  matched at −29.1781 dBFS (+0.0000 dB on A, +1.2609 dB on B; matched peaks
  −14.1716 / −14.2699 dBFS). The matched signed residual (`B − A`) read
  −17.2210 dBc RMS (−17.5639 dBc peak). A/B listening files remain local
  working artifacts and are not committed.
- **Verdict, patch-wide effects, and limits.** After selecting B on the
  mixed-oscillator A/B above, the owner reviewed its patch-wide circuit effects
  and directed shipping B (`SourcePrior::UpperRoot`, `~95.66 kΩ`) on `main`
  with recalibrated preset `Output Trim`s:
  - On `Pulse`-only (`SUB = 0`) patches, during the open half-period of the
    free-running `Tr19` `÷2` switch, negative `PULSE` swings below `−0.6 V`
    forward-bias `D6` into the `0 V` `SUB = 0` rail against `Rs = 95.66 kΩ`.
    That clamps negative excursions more strongly than `LowerRoot`, raises the
    `f_0/2` sub-octave bleed on an isolated 50 % pulse from `−38.49 dBc` to
    `−15.51 dBc`, and lowers isolated 50 % pulse RMS by `0.79 dB` relative to
    saw (`−0.77 dB` against `#439522`'s isolator take, inside the MKS-7's
    `0.79–0.83` nominal / `0.64–1.05` tolerance window).
  - On `Saw` + partial-`SUB` patches, `Saw`'s unipolar `+6 V` mean elevates the
    `WAVE` node when `Rs ≫ R_L`, back-biasing `D6` (`9.26 dB` stronger sub
    suppression at `55 %` `SUB`) and lengthening `C56`'s sub-hertz time
    constant (`10 µF · (Rs + R_L) ≈ 0.996 s`).
  - Across the 144 bundled sounds, raw gated RMS shifted by `−4.43 dB` to
    `+1.94 dB` (moving 32 slots outside `−36 ± 1 dB` under `1.4.8` trims);
    all 144 digital `Output Trim`s (`Source/DSP/YouKnowPresets.cpp`) were
    recalibrated to `−36 dBFS ± 1 dB` while preserving every 18-byte hardware
    tone and analog `VR1` position.
  `SourcePrior::LowerRoot` (`~4.98 kΩ`) remains available as an explicit
  reference prior. Because this choice was made by ear between two
  endpoint-compatible priors rather than from an MC5534A impedance or WAVE-node
  measurement, it changes the active product selection without changing the
  parameter's evidence class; mixed-source and WAVE-node captures remain open
  (`OQ-15`).

## Pending

- **Vref = 0.775 V (OQ-06).** Roland's era convention, recorded as the
  standing candidate. Adoption is a product decision, not a listening
  question.
