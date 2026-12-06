#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace AudioMetrics
{
    // ---- shared small helpers ------------------------------------------------

    inline bool allFinite (const std::vector<float>& s)
    {
        for (const float v : s) if (! std::isfinite (v)) return false;
        return true;
    }

    inline float peakAbs (const std::vector<float>& s)
    {
        float p = 0.0f; for (const float v : s) p = std::max (p, std::abs (v)); return p;
    }

    // One-pole low-pass (sub/low emphasis) sum-of-squares energy over a window.
    inline double subEnergy (const float* x, int n, double sampleRate, double cutoffHz = 120.0)
    {
        if (n <= 0) return 0.0;
        const double a = std::exp (-2.0 * 3.14159265358979323846 * cutoffHz / sampleRate);
        double y = 0.0, energy = 0.0;
        for (int i = 0; i < n; ++i)
        {
            y = (1.0 - a) * (double) x[i] + a * y;
            energy += y * y;
        }
        return energy;
    }

    // Localized transition score - the same click metric the release-gate and
    // E2E tests use (window 24), so a "click" here means what it means there.
    inline float localizedTransitionScore (const std::vector<float>& samples, int boundary)
    {
        constexpr int W = 24;
        constexpr float silenceEps = 1.0e-4f;
        if (boundary < W || boundary + W >= (int) samples.size())
            return 0.0f;
        double dEnergy = 0.0, sEnergy = 0.0; int count = 0;
        for (int i = boundary - W + 1; i < boundary; ++i)
        {
            const float d = samples[(size_t) i] - samples[(size_t) (i - 1)];
            dEnergy += (double) d * d; sEnergy += (double) samples[(size_t) i] * samples[(size_t) i]; ++count;
        }
        for (int i = boundary + 2; i < boundary + W; ++i)
        {
            const float d = samples[(size_t) i] - samples[(size_t) (i - 1)];
            dEnergy += (double) d * d; sEnergy += (double) samples[(size_t) i] * samples[(size_t) i]; ++count;
        }
        const float dRms = (float) std::sqrt (dEnergy / (double) std::max (1, count));
        const float sRms = (float) std::sqrt (sEnergy / (double) std::max (1, count));
        const float scale = std::max ({ silenceEps, dRms * 2.0f, sRms * 0.01f });
        return std::abs (samples[(size_t) boundary] - samples[(size_t) (boundary - 1)]) / scale;
    }

    // Short-window mean difference across a boundary - a DC-jump detector.
    inline float dcJump (const std::vector<float>& s, int boundary, int win = 64)
    {
        if (boundary < win || boundary + win >= (int) s.size()) return 0.0f;
        double before = 0.0, after = 0.0;
        for (int i = 0; i < win; ++i) { before += s[(size_t) (boundary - 1 - i)]; after += s[(size_t) (boundary + i)]; }
        return (float) std::abs (after / win - before / win);
    }

    // ---- timeline analysis (selection / loop-wrap continuity) ---------------
}
