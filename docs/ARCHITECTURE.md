# KickLock 2.2.0 Architecture

KickLock aligns the phase of a bass track against a sidechained kick in real time.
Version 2.2.0 is a pure KickLock 2 codebase with no v0.4.0 compatibility layer,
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
                                           • LIVE (0 ms elliptic IIR)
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
  (`decimFactor = max(1, floor(rate / 6000))`) over the 200 Hz low-passed input to keep
  startup and CPU flat across sample rates.
- **Rotation modes:** `FULL` rotates the full band, `SUB-TAPER` uses a rate-limited
  linear-phase FIR (`max(4096, 4 * latency)` FFT basis, ~4 ms target rate limiting)
  concentrated below `v2_sub_taper_freq`, and `LIGHT` toggles polarity.
- **Windowing:** `STUDIO` centers on `Optimize At`; `SHORT` is clamped to its causal
  maximum (`32 ms`); `LIVE` aligns over `[3.5 ms .. clamp(optimizeMs, 14, 30) ms]` with
  an 8 ms fade.
- **Onset detection:** `KickOnsetDetector` tracks fast/slow envelopes with cached
  threshold and retrigger coefficients (`fast >= thr && (fast > 1.35 * slow || slow < 0.5 * thr)`).
- **Post-processing:** `KickShapedDucker` auto-normalizes the sidechain envelope against
  a tracked peak (`-24 dBFS` floor, ~1.8 s release) so ducking percentage responds
  consistently across kick levels. `SubMonoProcessor` collapses lows to mono, and
  `PeakMonitorAndGuard` provides stereo-linked limiting and ~350 ms decayed peak telemetry.
- **Mode switching:** `ProcessorChain` caches reported host latency (updating only on
  change) and applies a 9 ms raised-cosine fade-in when switching latency modes.

## Parameters & State

`KickLockAudioProcessor` exposes 27 APVTS parameters (no legacy compatibility group):

- **19 `v2_*` parameters** (`src/dsp/v2/FactoryPresets.cpp`):
  `v2_align_mode`, `v2_latency_mode`, `v2_rotation_mode`, `v2_threshold_db`,
  `v2_optimize_at_ms`, `v2_optimize_at_sync`, `v2_retrigger_ms`, `v2_retrigger_sync`,
  `v2_manual_phase_deg`, `v2_sub_taper_freq`, `v2_duck_mode`, `v2_duck_amount`,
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
fields (NaN/Inf/out-of-range) into valid bounds.

## Threading & Scope Data Path

- **Audio thread:** Lock-free, allocation-free processing inside `ProcessorChain`.
  Publishes `ScopeFrame` snapshots through a `TripleBuffer<ScopeFrame>` roughly every
  16.4 ms (~61 Hz), including progressive capture slices and monotonic `triggerSeq`
  counters for LED flashes and onset lock.
- **Background worker:** Single `juce::Thread` owned by `ProcessorChain` solely to
  rebuild `SubTaperAllPassFIR` basis buffers when the sample rate or taper frequency
  changes (retired buffers freed off the audio thread).
- **UI thread:** `PluginEditor` consumes `ScopeFrame` snapshots without touching DSP
  state. `ScopeView` caches rendered waveforms in a physical-resolution `juce::Image`
  and uses a tiled 8×8 diagonal hatch image for cancellation fills.

## Dual-View UI (`SIMPLE` / `PRO`)

Both views bind directly to the same APVTS parameters and `ScopeView` instance; switching
`SIMPLE ↔ PRO` only changes layout and never alters audio or resets DSP.

- **`SIMPLE` (default, `700 × 470`):** Compact header (`SIMPLE | PRO`, preset, bypass,
  theme, scale), `ScopeView` in compact mode with status pill and onboarding overlay,
  4 large dials (`Threshold` with trigger LED, `Optimize At`, `ReTrigger`, and smart
  `Duck` that auto-switches `v2_duck_mode` from `Off` to `Low-Only` when raised above
  `0.5%`), plus a `Peak Guard` toggle.
- **`PRO` (`920 × 580`, or `920 × 710` with `Manual / Advanced`):** Full studio header
  (`ALIGN`, `LATENCY`, `ROTATION`, preset, A/B/Copy, Undo/Redo, bypass, theme, scale),
  full `ScopeView` (`Ghost`, `Sum`, `Neg vZoom`, `Freeze`), `TelemetryStrip` (coherence,
  last hit angle, 8-hit Clash Map, Peak / Δ dB, `OVER`, `Auto Align Once`), 5 primary
  dials with sync selectors, and the expandable `Manual / Advanced` row with dimmed
  (`alpha = 0.42`) inactive controls.

## Verification

CTest runs 7 product test suites plus `pluginval_vst3` (strictness 10):
`KickLockAudioSmokeTests`, `KickLockAudioAcceptanceTests`, `KickLockAudioStressTests`,
`KickLockHostAcceptanceTests`, `KickLockGuiAcceptanceTests`,
`KickLockMalformedStateTests`, `KickLockV2DspTests`, and `pluginval_vst3`.
