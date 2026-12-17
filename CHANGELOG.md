# Changelog

All notable changes to KickLock are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

## [2.3.1]

### Changed
- Studio prioritizes kick and bass fundamentals below 120 Hz in the analysis
  path and compensates for envelope delay on sustained bass. The audio path stays full band.
- Simple keeps the last hit visible between kicks and scales both traces together.
  Pro smooths the spectrum decay.

### Fixed
- Stop repeated phase decisions on individual cycles of long kick tails.
  Use transient strength to distinguish closely spaced hits at short retrigger times.
- Preserve scope triggers during fast rolls and keep completed captures available
  between editor updates.
- Reject residual filter energy in Live when the input bass has stopped.
- Recalculate retrigger and duck release times when the host changes sample rate.
- Restore discrete parameters without briefly switching bypass or listen mode.
- Prevent invalid input samples from contaminating later audio blocks.

## [2.3.0]

### Added
- Native-rate FFT Spectrum in Pro alongside the triggered waveform, Clash Map
  and A/B controls. Spectrum processing stays off the audio thread.
- Simple shows the active alignment, latency, rotation and duck choices, and
  distinguishes sidechain detection from a usable phase decision.
- In Studio Full, an attack safeguard keeps the first 15 ms untouched when an
  otherwise strongly supported body correction would substantially weaken them.

### Fixed
- Low-Only ducking no longer rotates the bass at unity and does not boost a
  stationary signal around the crossover. Duck Auto works with the editor closed;
  stored Off/Full/Low settings and normalized automation values are retained.
- Per-Hit decisions apply to their own hits, reject weak or Side-dominant
  references and fade back to the manual or neutral baseline. Antiphase stereo
  kicks can trigger ducking without supplying an invented phase target.
- In Live, the inactive path is transparent; Light changes only polarity.
  Switching reported latency is deferred until the transport is confirmed stopped.
- Sample Guard now explicitly describes bass-only sample-peak protection, not
  true-peak limiting or a master-bus ceiling.

## [2.2.0]

### Added
- Dual-view UI in one plugin: minimal `SIMPLE` mode (`700 × 470`, default) with
  onboarding overlay, trigger LED, status pill, smart single-knob `Duck` (auto-enables
  `Low-Only` mode), and `Peak Guard`, plus full `PRO` studio mode (`920 × 580` /
  `920 × 710`) with inactive-control dimming and persistent `uiViewMode` preference.
- Concise architecture overview in `docs/ARCHITECTURE.md`.

### Changed
- Removed all v0.4.0 legacy code, analysis threads, compatibility parameters, dead UI,
  obsolete docs, and legacy tests; state serialization now uses strict fail-closed
  `stateVersion = 2` with full sanitization.
- Optimized the KickLock 2 DSP core: fixed 512-point decimated FFT in
  `AnalyticPhaseEstimator`, smaller/rate-limited `SubTaperAllPass` FIR basis rebuilds,
  cached onset detector coefficients, cached host latency updates, 9 ms raised-cosine
  latency-mode crossfade, and smoothed manual filter/crossover parameters.
- Upgraded the trigger-locked oscilloscope to ~61 Hz progressive updates with a
  physical-scale cached waveform layer and tiled diagonal cancellation hatching.
- Calibrated DSP response: auto-normalized `KickShapedDucker` (consistent response
  across kick levels, tuned `EDM Tight` and `Techno Rumble` presets), honest
  `SHORT` (32 ms max) and `LIVE` (14–30 ms) `Optimize At` windows, and softer 808
  onset detection.

### Removed
- v0.4.0 backwards compatibility (`KLNoteMap`, `KLDynamicStateMap`, `Legacy Compatibility`
  group, and legacy v0.4.0 documentation).

## [2.0.0]

### Added
- Trigger-locked Kick/Bass/Sum oscilloscope with cancellation hatching, an adjustable
  Optimize At marker, peak telemetry and an eight-hit Clash Map in a native JUCE 8 editor.
- Six factory presets, Dark/Light themes, UI scaling and a Manual / Advanced panel.
- Kick Ducker, Sub Mono, stereo-linked Peak Guard and latency-aligned Clickless Bypass.

### Changed
- Replaced the Learn playback engine with PER-HIT, FOLLOW and STATIC alignment,
  FULL, SUB-TAPER and LIGHT rotation, and STUDIO, SHORT and zero-latency LIVE modes.
- Release CI builds and runs the full CTest suite, including VST3 host acceptance
  and pluginval strictness 10 against the bundle.

### Compatibility
- Preserved plugin identity and v0.4.0 parameter IDs. Legacy state loads with
  manual settings preserved; legacy learned maps no longer drive playback.

## [0.4.0] - 2026-08-03

### Dynamic input-state hardening
- Added fixed `DynamicInputStatus` reporting for `NoSidechain`,
  `WaitingForKick`, `WaitingForBass`, `SignalTooLow`, and `Active`.
- Dynamic runtime now gates captures and matcher input on held kick/bass
  activity and clears Hold, State/Service selection, unfinished fingerprints,
  and stale measurement work after usable input expires.
- Normal gaps between hits remain inside the approximately 1.5 second activity
  hold; signal return begins with a new fingerprint before a State can reactivate.

### Layout fix
- Main bus layouts now accept only mono-to-mono and stereo-to-stereo.
  Optional sidechain disabled, mono, and stereo layouts remain supported.

### Compatibility
- Canonical APVTS IDs remain the primary editor, preset, Apply, and automation
  path. Legacy IDs remain available under the `Legacy Compatibility` host group.
- Legacy-only state payloads migrate to canonical values without changing the
  audible result; DynamicStateMap v1, stable IDs, serialization, thresholds,
  correction ranges, PDC, and DSP package math are unchanged.
- Added JUCE FetchContent `core.longpaths=true` and removed the local
  `playHead` shadowing warning.

### Release changes
- Raised the project/plugin version to 0.4.0 and added dedicated Windows x64
  VST3, macOS universal VST3, and macOS universal AU release artifacts.
- Release workflows now require Windows Authenticode and macOS Developer ID /
  notarization secrets before creating a GitHub Release; unsigned fallback
  releases are not published.
- Updated the automated QA scope, Mermaid routing documentation, and release
  notes extraction to use only this 0.4.0 section.
- Added a sound-engineer Dynamic Mode guide and included it with evaluation
  archives so signal-loss/recovery behavior can be checked after download.

## [0.3.1] - 2026-07-16

### Added
- **Conflict-aware Dynamic Learn.** Learn can localize different conflict
  regions, cluster conflict states, and select the learned state at runtime
  from a bounded fingerprint matcher instead of live MIDI pitch.
- **Pitch octave safety coverage.** Worker-side octave resolution promotes a
  higher octave only with periodicity and harmonic evidence; unresolved cases
  remain global-only. Recorded CC0 A1 and C2 bass fixtures supplement the
  deterministic C1/B1/A1/C2 regression cases.

### Changed
- **Dynamic state transitions remain smooth under dense triggers.** Runtime
  state selection and the live processor path are covered by regression tests.

### Notes
- Original-project real kick/bass stems are still required for final end-to-end
  validation of the reported DAW session; the gated integration test skips
  until `tests/assets/real_kick.wav` and `real_bass.wav` are supplied.

## [0.2.5] - 2026-07-15

### Added
- **Offline full-loop note segmentation for Dynamic Learn.** Learn builds the
  per-note pitch map from a non-causal offline analysis of the whole captured
  bass loop, instead of the live PitchTracker value frozen at each kick. This
  removes the common “0 notes / NO MAP” failure on note transitions and swung
  material when kick and bass honestly overlap.
- **Honest per-note Learn diagnostics.** Each observed note reports
  *learned*, *not enough kick overlaps (N/4)*, or *outside correction window*.
  During capture the UI shows a live “notes detected: N” status; after Learn,
  chips list notes with Freq/Q/hits on click.

### Notes
- Bass that truly sits outside the correction window still fails honestly —
  offline segmentation does not rescue late-arrangement material.
- Delay budget (±20 ms), post-roll, minimum hits per note, pitch-agreement
  thresholds, kick handling (reference only), and NoteMap serialization schema
  are unchanged.

## [0.2.1]

### Fixed
- **macOS build compatibility.** Use portable synchronized access
  for the Learn worker session and correct a const Timer test helper, enabling
  Release VST3/AU builds on Xcode.

## [0.2.0]

### Added
- **Static / Dynamic workflow UI.** A host-automatable Static/Dynamic selector,
  Dynamic Strength control, Learn progress, per-note chips, runtime status, and
  Apply Learn / Discard / Clear Map actions now use the existing processor
  state machine and map APIs.
- **Per-note Learn maps.** Learn captures a pending map, requires explicit
  Apply, persists the applied map, and supports map-aware Revert and Clear Map.
- **Release QA matrix.** `docs/QA_MATRIX.md` records automated coverage and
  manual DAW follow-ups without claiming host checks that were not run.

### Changed
- **Lifecycle and CI hardening.** Timer callback teardown and blocking worker
  completion paths are covered by deterministic lifecycle tests; CI continues
  to run Windows/macOS pluginval strictness 10 and Linux ASan/UBSan tests.
- **Compatibility.** Sessions without Dynamic parameters or a note map restore
  as Static with no map.

### Phase -1 — Static stabilization (pre-feature baseline)

Brings the current Static path to an honest, frozen baseline before the
Static/Dynamic work begins. No new user-facing controls are added.

#### Changed
- **Removed hidden high-band processing.** The undocumented, sidechain-reactive
  `DynamicTransientEQ` that boosted ~3.5 kHz on the high band by up to +10 dB has
  been removed from `MultibandPhaseCore`. The high band is now a plain
  latency-compensated passthrough, matching the intended architecture
  (low band corrected, high band compensated). This is the only audible change
  in this release and it only affects material where a kick sidechain was
  present with the crossover engaged.
- **Completed A/B compare-slot serialization.** Crossover enable, crossover
  frequency, delay interpolation and Pitch Follow are now persisted per compare
  slot, so no `ParameterSnapshot` field is lost across save → reload → A/B
  switch. Older projects that predate these fields load unchanged.

#### Added
- **`RevertBundle` foundation.** Revert now routes through a single rollback
  bundle captured once by `ensureRevertBundleCaptured()`, laying the groundwork
  for map-aware Revert in later phases. Existing Analyze → Apply → Revert
  behavior is unchanged.
- **Static stabilization tests** (`tests/DynamicModeTests.cpp`): high-band
  transparency (T0), a deterministic Static golden baseline with block-size and
  sample-rate coverage (T1), and full parameter / A-B serialization completeness
  (T2).
- **CI validation gate.** GitHub Actions now builds the tests, runs `ctest`
  (including pluginval strictness 10 on Windows and macOS), and adds a Linux
  ASan/UBSan job. The release workflow is gated on all build/test/validation jobs.

[Unreleased]: https://github.com/JosephIsrafilov/Kicklock/compare/main...HEAD
