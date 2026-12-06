# KickLock 2.0

KickLock aligns the phase of a bass track to a sidechained kick. Place it on
bass, send the kick to the plugin sidechain, and use the trigger-locked scope
to see where the signals reinforce or cancel each other. Drag **Optimize At**
to move the analysis window; the **Clash Map** shows the last eight hits.

| Control | Modes |
| --- | --- |
| Latency | **STUDIO** 96 ms, **SHORT** ~43 ms at 48 kHz, **LIVE** 0 ms |
| Align | **PER-HIT** decides once per detected kick; **FOLLOW** tracks phase while the kick is usable; **STATIC** uses the manual angle or Auto Align Once. |
| Rotation | **FULL** rotates the full band; **SUB-TAPER** concentrates rotation in the lows; **LIGHT** chooses polarity instead of continuous rotation. |

The optional post-processing controls are **Kick Ducker**, **Sub Mono**,
**Peak Guard**, and **Clickless Bypass**. Use **Manual / Advanced** for signed
delay, polarity, phase filter, crossover, and Bass / Sum / Kick / Delta monitoring.
For detuned unison or a drifting bass phase, prefer FULL or SUB-TAPER to LIGHT:
polarity alone cannot correct a continuously changing phase.

## Opening v0.4.0 projects

The plugin identity and legacy parameter IDs are unchanged. Version 2.0 loads
v0.4.0 state, preserves the manual controls and reads the legacy map data.
Migrated sessions start in **STATIC** with the new post effects off. The old
Learn-driven playback engine has been replaced, so projects using it may render
differently. Bounce tracks in v0.4.0 first if you need the original sound exactly.

## Build and test

Requires CMake 3.22+, a C++20 toolchain, Git, and the JUCE platform dependencies.
Use a Visual Studio developer shell on Windows with Ninja; on Linux run CTest
under `xvfb-run -a` if no display is available.

```sh
cmake -S . -B build-local -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-local --config Release --parallel
ctest --test-dir build-local -C Release --output-on-failure
```

The build produces VST3 and Standalone artifacts (plus AU on macOS) under
`build-local/KickLock_artefacts/Release/`. CTest runs all nine product suites and,
by default, pluginval at strictness 10 against the VST3 bundle. Use
`-DPLUGINVAL_EXECUTABLE=/path/to/pluginval` for a local binary, or
`-DKICKLOCK_ENABLE_PLUGINVAL=OFF` for an offline run of the nine product suites.
