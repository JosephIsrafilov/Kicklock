#pragma once

#include <array>
#include <cstdint>

namespace kicklock::v2
{
inline constexpr int kScopeSamples = 512;
struct ScopeFrame
{
    struct ClashHit { float coherence, thetaDeg, sumPeakDb; bool valid; std::uint32_t seq; };
    std::array<float, kScopeSamples> kick, bassPre, bassPost, sum, duckGain;
    float thetaDeg, coherence, sumPeakDb, peakDeltaDb, optimizeAtMs, windowMs;
    std::array<ClashHit, 8> clashMap;
    bool sidechainPresent, bypassed, overZeroDb, autoAlignOnceActive;
    int latencySamples, alignMode, latencyMode, rotationMode;
    std::uint64_t frameSeq;
};
}
