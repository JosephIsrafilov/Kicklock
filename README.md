# KickLock 2.3.1

KickLock aligns the phase of a bass track to a sidechained kick. Place it on
bass, send the kick to the plugin sidechain, and watch the trigger-locked scope
show where the signals reinforce or cancel each other. Drag **Optimize At** to
move the analysis window; in **PRO** view, the **Clash Map** tracks the last
eight hits.

## Dual-View Interface

Switch between **SIMPLE** and **PRO** in the header at any time — both views
control the exact same engine and parameters without changing audio.

- **SIMPLE** (default, `700 × 470`): minimal workflow with the live scope,
  honest alignment status, active alignment/latency/rotation/duck modes,
  **Sample Guard**, and four large controls (**Threshold**, **Optimize At**,
  **ReTrigger**, **Duck**). **Auto** uses Low-Only with an Off base mode;
  disable Auto for explicit Off. Factory presets and old projects keep their
  stored modes.
- **PRO** (`920 × 580`, or `920 × 710` with **Manual / Advanced**): full studio
  controls, **A/B + Copy**, **Undo/Redo**, **Ghost / Sum / Neg vZoom / Freeze**
  scope toggles, **Spectrum**, **Clash Map**, peak telemetry, **Auto Align Once**, and dimming
  for controls inactive in the current mode.

**Last Hit** shows the most recent Per-Hit decision for about one beat.
The correction still releases between hits. The two traces in Simple share
one vertical scale, so their relative levels stay visible. **Low Confidence**
means the current hit did not supply a reliable phase estimate.

Start with Studio, Per Hit and Full when mixing. Live runs without lookahead,
so it cannot correct the start of a hit after measuring its body.

## Engine Modes

| Control | Modes |
| --- | --- |
| Latency | **STUDIO** 96 ms, **SHORT** ~43 ms at 48 kHz (causal window up to 32 ms), **LIVE** 0 ms (Per-Hit window clamped to 14–30 ms) |
| Align | **PER-HIT** decides once per kick, rejects weak or Side-dominant references, and fades back to the manual/neutral baseline between passages; **FOLLOW** tracks phase while the kick is usable; **STATIC** uses the manual angle or Auto Align Once. |
| Rotation | **FULL** rotates the full band; **SUB-TAPER** concentrates rotation in the lows; **LIGHT** chooses polarity instead of continuous rotation. |

Choose the latency mode while stopped and let the new PDC settle before
restarting playback. If a host does not provide stopped processing callbacks,
reinitialize the plugin or audio engine. **Live** means zero reported PDC,
not zero detection time: in Per-Hit a new decision needs about 14–30 ms,
then a short fade. Use Studio or Short if the very first attack must be aligned.

The auto-normalized **Kick Ducker** adapts its depth to kick level and leaves
bass unchanged at unity. **Sample Guard** monitors the mono kick plus either
bass channel, reducing only bass; it is neither a true-peak limiter nor a
master-bus ceiling. Other options include **Sub Mono**
and latency-aligned **Clickless Bypass**. Use **Manual / Advanced** for signed
delay, polarity, phase filter, crossover, and Bass / Sum / Kick / Delta monitoring.
For detuned unison or a drifting bass phase, prefer **FULL** or **SUB-TAPER**
to **LIGHT**: polarity alone cannot correct a continuously changing phase.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for signal flow, APVTS
parameters, threading, and state format details.

## Build and Test

Requires CMake 3.22+, a C++20 toolchain, Git, and the JUCE platform dependencies.
Use a Visual Studio developer shell on Windows with Ninja; on Linux run CTest
under `xvfb-run -a` if no display is available.

```sh
cmake -S . -B build-local -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-local --config Release --parallel
ctest --test-dir build-local -C Release --output-on-failure
```

The build produces VST3 and Standalone artifacts (plus AU on macOS) under
`build-local/KickLock_artefacts/Release/`. CTest runs all eight product suites
plus `pluginval` at strictness 10 against the VST3 bundle. Use
`-DPLUGINVAL_EXECUTABLE=/path/to/pluginval` for a local binary, or
`-DKICKLOCK_ENABLE_PLUGINVAL=OFF` to run the eight product suites without downloading pluginval.
