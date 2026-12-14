# KickLock 2.1

KickLock aligns the phase of a bass track to a sidechained kick. Place it on
bass, send the kick to the plugin sidechain, and use the trigger-locked scope
to see where the signals reinforce or cancel each other. Drag **Optimize At**
to move the analysis window; the **Clash Map** shows the last eight hits.

| Control | Modes |
| --- | --- |
| Latency | **STUDIO** 96 ms, **SHORT** ~43 ms at 48 kHz, **LIVE** 0 ms |
| Align | **PER-HIT** decides once per detected kick; **FOLLOW** tracks phase while the kick is usable; **STATIC** uses the manual angle or Auto Align Once. |
| Rotation | **FULL** rotates the full band; **SUB-TAPER** concentrates rotation in the lows; **LIGHT** chooses polarity instead of continuous rotation. |

**Smart Auto** is the starting preset for new instances. Send the kick to the
sidechain and leave the controls at their defaults. In Studio / Per-Hit / Full,
it compares 16 rotations against the dry bass below 200 Hz, checking both the
first 80 ms and the Optimize At window. It skips uncertain changes, requires a
predicted 0.5 dB improvement in the combined score and returns to neutral after
180 ms without another decision. Turn off both Smart Auto and Energy 16 for the
original Per-Hit behaviour. Older sessions do not enable Smart Auto on load.

**Energy 16** is an optional Studio / Per-Hit / Full estimator. It tests 16 phase
angles (22.5° apart) for the strongest weighted kick + bass sum.
Threshold measures transient contrast rather than an absolute level. The all-pass
pair changes phase even between hits. The 60 ms window around Optimize At starts
no earlier than the trigger. The 10 ms turn begins at the delayed hit or when
analysis finishes, whichever is later (4 ms after the hit at 70 ms).
Choose **Per-Hit 70 ms** to try it. Other modes use their original estimators.

The optional post-processing controls are **Kick Ducker**, **Sub Mono**,
**Peak Guard**, and **Clickless Bypass**. Use **Manual / Advanced** for signed
delay, polarity, phase filter, crossover, and Bass / Sum / Kick / Delta monitoring.
For detuned unison or a drifting bass phase, prefer FULL or SUB-TAPER to LIGHT:
polarity alone cannot correct a continuously changing phase.

## Opening v0.4.0 projects

The plugin identity and legacy parameter IDs are unchanged. Version 2.1 loads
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


### Windows pre-push check

Run `./pre_push.cmd` from PowerShell to check the current working tree. This
requires Visual Studio C++ x64 with CMake/Ninja, Rust (`rustc`, no crates),
Git and PowerShell 7.3+. It checks staged and unstaged diffs, builds Release
incrementally in `build-local`, runs all CTest suites including pluginval 10,
and verifies Standalone and `build-local/KickLock-Windows-VST3.zip` using the
same packaging script as GitHub Actions. A failure stops the check. Linux and
macOS (including auval) still need their own runners.

Optional for Git for Windows: `git config --local core.hooksPath .githooks`
enables this on push if you do not already use another hooks directory. The
hook requires a clean tree and pushes of the checked-out commit; ref deletions
need no build. Undo with `git config --local --unset core.hooksPath`.
