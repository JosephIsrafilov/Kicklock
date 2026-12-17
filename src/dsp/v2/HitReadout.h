#pragma once
#include "ScopeFrame.h"
#include <algorithm>
#include <cmath>

namespace kicklock::v2
{
// UI history only. Never feed this result back into the phase engine.
struct HitReadout
{
    double remaining = 0;
    int latency = -1, rotation = -1;
    std::uint32_t trigger = 0;
    bool valid = false, wide = false;
    float coherence = 0, angle = 0, delta = 0;

    void update(ScopeFrame& f, double elapsed, double bpm, bool connected) noexcept
    {
        f.hasLastHit = false;
        remaining -= elapsed;
        if (!connected || f.bypassed || f.alignMode != 0 || latency != f.latencyMode
            || rotation != f.rotationMode)
            remaining = 0;
        latency = f.latencyMode;
        rotation = f.rotationMode;
        if (!connected || f.bypassed || f.alignMode != 0)
            return;

        if (f.sidechainDetected && (f.alignmentValid || f.alignmentRejected))
        {
            if (remaining <= 0 || trigger != f.triggerSeq || valid != f.alignmentValid)
            {
                trigger = f.triggerSeq;
                valid = f.alignmentValid;
                wide = f.wideKick;
                coherence = f.coherence;
                delta = f.peakDeltaDb;
                const auto& hit = f.clashMap[(trigger - 1u) % f.clashMap.size()];
                angle = hit.valid && hit.seq == trigger ? hit.thetaDeg : f.thetaDeg;
                remaining = std::clamp(60.0 / (bpm > 0 && std::isfinite(bpm) ? bpm : 120) + 0.20, 0.55, 1.5);
            }
            if (f.triggerLocked && f.validSamples == kScopeSamples)
                delta = f.peakDeltaDb;
        }
        if (remaining <= 0) return;
        f.hasLastHit = true;
        f.lastHitValid = valid;
        f.lastHitWide = wide;
        f.lastHitCoherence = coherence;
        f.lastHitAngle = angle;
        f.lastHitDelta = delta;
    }
};
}
