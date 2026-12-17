# KickLock 2.3.1 Architecture

KickLock aligns the phase of a bass track against a sidechained kick in real time.
Version 2.3.1 is a pure KickLock 2 codebase with no v0.4.0 compatibility layer,
legacy analysis threads, or legacy parameter groups.

## Signal Flow

```text
Main Input (Mono/Stereo Bass) ──► [Manual Stage: Delay / Polarity / Allpass / Crossover]
Sidechain (Optional Kick)    ──► [KickOnsetDetector] ──► [AnalyticPhaseEstimator]
                                                                │
                                                                ▼
                                           [PhaseAlignmentEngine × 3 Latency Modes]
                                           • STUDIO (96 ms linear-phase FIR)
                                           • SHORT (~43 ms @ 48 kHz partitioned)
                                           • LIVE (0 ms; IIR only for active Full rotation)
                                                                │
                                                                ▼
                               [Rotation: FULL / SUB-TAPER / LIGHT] ──► [DualBranchCrossfader]
                                                                │
                                                                ▼
                       [KickShapedDucker] ──► [SubMonoProcessor] ──► [PeakMonitorAndGuard]
                                                                │
                                                                ▼
                                    [ClicklessBypass] ──► [Listen: Bass/Sum/Kick/Delta]
                                                                │
                                                                ▼
                                                     Output (Mono/Stereo)
```

- **Phase estimation:** `AnalyticPhaseEstimator` runs a fixed 512-point decimated FFT
  (`decimFactor = max(1, floor(rate / 6000))`) over low-passed input. Studio uses a 120 Hz
  cutoff with up to 3.5 ms of Hann window compensation for sustained bass.
  Fresh notes retain the early cycles when there is enough pre-onset history.
  Short and Live use 200 Hz. These filters only affect the analysis path.
- **Rotation modes:** `FULL` rotates the full band, `SUB-TAPER` uses a rate-limited
  linear-phase FIR (`max(4096, 4 * latency)` FFT basis, ~4 ms target rate limiting)
  concentrated below `v2_sub_taper_freq`, and `LIGHT` toggles polarity.
- **Windowing:** `STUDIO` centers on `Optimize At`; `SHORT` is clamped to its causal
  maximum (`32 ms`); `LIVE` aligns over `[3.5 ms .. clamp(optimizeMs, 14, 30) ms]` with
  a short fade; zero PDC is not instantaneous acquisition. In Per-Hit,
  lookahead estimates are scheduled against their own delayed hits; a rejected
  hit restores the manual/neutral baseline, and the correction expires 180 ms
  after the rendered onset. In Studio Full with no manual offset, the attack check compares
  the predicted sum over the first 15 ms with the dry sum. For coherence
  below 0.5, an attack loss over 1 dB with positive body gain defers the
  rotation. For coherence at least 0.8 the corresponding thresholds are
  2 dB loss and approximately 1 dB body gain. The original signal is the neutral Live path;
  Live Light acts on its polarity, without the elliptic IIR phase coloration.
- **Onset detection:** `KickOnsetDetector` tracks fast/slow envelopes with cached
  threshold and retrigger coefficients. The slow reference follows the fast
  envelope to avoid triggering on each cycle of a sustained kick. Below
  80 ms retrigger, changes in sample-to-sample slope confirm new strokes
  while the reference is above half the threshold.
  Detection and ducking use the stereo channel peak; phase and summed monitoring
  use Mid. A Side-dominant low-end reference is rejected instead of guessing a
  channel. A hard-panned kick still has usable Mid.
- **Post-processing:** `KickShapedDucker` auto-normalizes the sidechain envelope against
  a tracked peak (`-24 dBFS` floor, ~1.8 s release) so ducking percentage responds
  consistently across kick levels. Low-Only uses two parallel low-pass deltas
  forming a shelving response: a bit-transparent dry signal at unity, no
  steady-state crossover boost, and a smoothed correction under automation.
  `SubMonoProcessor` collapses lows to mono. `PeakMonitorAndGuard` offers linked
  bass-only sample-peak reduction against mono kick + bass, not true-peak limiting.
- **Mode switching:** A requested latency change is deferred while playing.
  When the host provides a stopped processing callback, the message thread
  advertises the requested latency, then the audio engine adopts that mode at a
  block boundary with a 9 ms fade-in. Allow PDC to settle before resuming.
  Without a stopped update, the choice is applied at the next prepare.

## Parameters & State

`KickLockAudioProcessor` exposes 28 APVTS parameters (no legacy compatibility group):

- **20 `v2_*` parameters** (`src/dsp/v2/FactoryPresets.cpp`):
  `v2_align_mode`, `v2_latency_mode`, `v2_rotation_mode`, `v2_threshold_db`,
  `v2_optimize_at_ms`, `v2_optimize_at_sync`, `v2_retrigger_ms`, `v2_retrigger_sync`,
  `v2_manual_phase_deg`, `v2_sub_taper_freq`, `v2_duck_mode`, `v2_duck_amount`, `v2_duck_auto`,
  `v2_duck_crossover`, `v2_duck_release_ms`, `v2_sub_mono_enable`, `v2_sub_mono_freq`,
  `v2_peak_guard`, `v2_listen_mode`, `v2_bypass`.
- **8 manual/expert parameters** (`src/PluginProcessor.cpp`):
  `delay_ms`, `polarity_invert`, `allpass_enable`, `allpass_freq`, `rotatorQ`,
  `rotatorStages`, `crossover_enable`, `crossover_freq`.

Six factory presets live in `FactoryPresets.cpp` (`EDM Tight`, `Psytrance Rolling`,
`Trap 808 Glide`, `Techno Rumble`, `Live Zero-Latency`, `Neutral`), alongside A/B compare
slots, Undo/Redo, and UI preferences (`uiViewMode`, `uiTheme`, `uiScale`, `negativeVZoom`,
`showGhost`, `showSum`).

Serialized state uses `stateVersion = 2`. `setStateInformation` fails closed on empty or
truncated headers, unknown root tags, or unsupported versions, and sanitizes all numeric
fields (NaN/Inf/out-of-range) into valid bounds. New instances default to Duck
Auto (when Off, smoothly apply the Low-Only amount; Full/Low-Only take
precedence). States and A/B snapshots missing this new boolean load with Auto
off; the three existing normalized Duck Mode automation values are unchanged.

## Threading & Scope Data Path

- **Audio thread:** Lock-free, allocation-free processing inside `ProcessorChain`.
  Publishes `ScopeFrame` snapshots through a `TripleBuffer<ScopeFrame>` roughly every
  16.4 ms (~61 Hz), including progressive capture slices and monotonic `triggerSeq`
  counters for LED flashes and onset lock. A fixed queue preserves triggers
  through lookahead. A second triple buffer retains the last finished or
  interrupted capture when the UI misses an update. HitReadout holds display
  history independently of the audio correction. A separate opt-in native-rate
  4096-sample triple buffer supplies the Pro Spectrum without FFT on the
  audio thread or analysis of the aliased waveform samples.
- **Background worker:** Single `juce::Thread` owned by `ProcessorChain` solely to
  rebuild `SubTaperAllPassFIR` basis buffers when the sample rate or taper frequency
  changes (retired buffers freed off the audio thread).
- **UI thread:** `PluginEditor` consumes `ScopeFrame` snapshots without touching DSP
  state. `ScopeView` caches rendered waveforms in a physical-resolution `juce::Image`
  and uses a tiled 8×8 diagonal hatch image for cancellation fills. Spectrum
  FFT/windowing runs only on the UI thread for new native-rate frames.

## Dual-View UI (`SIMPLE` / `PRO`)

Both views bind directly to the same APVTS parameters and `ScopeView` instance; switching
`SIMPLE ↔ PRO` only changes layout and never alters audio or resets DSP.

- **`SIMPLE` (default, `700 × 470`):** Compact header (`SIMPLE | PRO`, preset, bypass,
  theme, scale), `ScopeView` in compact mode with status pill and onboarding overlay,
  active status/processing-mode readout, four dials (`Threshold`, `Optimize At`,
  `ReTrigger`, `Duck`), an independent Duck Auto toggle, and a `Sample Guard` toggle.
- **`PRO` (`920 × 580`, or `920 × 710` with `Manual / Advanced`):** Full studio header
  (`ALIGN`, `LATENCY`, `ROTATION`, preset, A/B/Copy, Undo/Redo, bypass, theme, scale),
  full `ScopeView` (`Ghost`, `Sum`, `Neg vZoom`, `Freeze`, `Spectrum`), `TelemetryStrip` (coherence,
  last hit angle, 8-hit Clash Map, Peak / Δ dB, `OVER`, `Auto Align Once`), 5 primary
  dials with sync selectors, and the expandable `Manual / Advanced` row with dimmed
  (`alpha = 0.42`) inactive controls.

## Verification

CTest runs 7 product test suites plus `pluginval_vst3` (strictness 10):
`KickLockAudioSmokeTests`, `KickLockAudioAcceptanceTests`, `KickLockAudioStressTests`,
`KickLockHostAcceptanceTests`, `KickLockGuiAcceptanceTests`,
`KickLockMalformedStateTests`, `KickLockV2DspTests`, and `pluginval_vst3`.
