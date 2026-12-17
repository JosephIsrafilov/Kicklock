#pragma once

#include <array>
#include <cstdint>

namespace kicklock::v2
{
inline constexpr int kScopeSamples = 512;
inline constexpr int kScopePreTriggerSamples = 45;
inline constexpr int kSpectrumSamples = 4096;
struct SpectrumFrame
{
    std::array<float, kSpectrumSamples> kick, bassPre, bassPost;
    double sampleRate = 48000;
};
struct ScopeFrame
{
    struct ClashHit { float coherence, thetaDeg, sumPeakDb; bool valid; std::uint32_t seq; };
    std::array<float, kScopeSamples> kick, bassPre, bassPost, sum, duckGain;
    float thetaDeg, coherence, sumPeakDb, peakDeltaDb, optimizeAtMs, windowMs;
    std::array<ClashHit, 8> clashMap;
    bool triggerLocked, sidechainPresent, bypassed, overZeroDb, autoAlignOnceActive;
    int latencySamples, alignMode, latencyMode, rotationMode;
    bool sidechainDetected = false, alignmentValid = false, alignmentRejected = false, wideKick = false;
    int validSamples = kScopeSamples;
    std::uint32_t triggerSeq = 0;
    std::uint64_t frameSeq;
    bool interrupted = false;
    bool hasLastHit = false, lastHitValid = false, lastHitWide = false;
    float lastHitCoherence = 0, lastHitAngle = 0, lastHitDelta = 0;
};
}
