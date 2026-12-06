#pragma once

#include "AudioTestHarness.h"
#include "AudioMetrics.h"

namespace AudioSuite
{
    inline RenderResult render (AudioTestHarness& harness, const ResolvedFixture& fx, const TransportPlan& plan)
    {
        KickLockAudioProcessor processor;
        harness.prepareProcessor (processor);
        return harness.render (processor, fx, plan);
    }

    inline int lastHit (const kicklock::v2::ScopeFrame& frame)
    {
        int seq = 0;
        for (const auto& hit : frame.clashMap)
            if (hit.valid)
                seq = std::max (seq, (int) hit.seq);
        return seq;
    }

    inline double worstBoundaryTransitionScore (const RenderResult& r, const TransportPlan& plan)
    {
        int boundary = 0;
        double worst = 0;
        for (const auto& b : plan.blocks)
        {
            // The start of the first input block is not a block transition.
            if (boundary > 0)
            {
                const auto out = AudioMetrics::localizedTransitionScore (r.output, boundary + r.latency);
                const auto dry = AudioMetrics::localizedTransitionScore (r.dryBassReference, boundary);
                worst = std::max (worst, (double) out - dry);
            }
            boundary += b.numSamples;
        }
        return worst;
    }

    // Exactly the same stems, block partition and splices, with only host
    // transport flags/positions changed. Any added transport click fails bitwise.
    inline TransportPlan straightTransport (TransportPlan plan)
    {
        plan.hasLoopRegion = false;
        int position = 0;
        for (auto& block : plan.blocks)
        {
            block.frame = { position, block.numSamples, true, false };
            position += block.numSamples;
        }
        return plan;
    }
}
