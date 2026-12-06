#pragma once

#include "ZeroLatencyPartitionedConvolver.h"

namespace kicklock::v2
{
class LinearPhaseHilbertFIR
{
public:
    void prepare(double sampleRate, int channels);
    void reset() noexcept;
    void process(const float* const* input, float* const* inPhase, float* const* quadrature, int frames) noexcept;
    void feedSampleOnly(const float* const* input) noexcept;
    int getLatencySamples() const noexcept { return latency; }

private:
    ZeroLatencyPartitionedConvolver convolution;
    std::array<std::vector<float>, 2> delay;
    int latency = 0;
    int channels = 0;
    int position = 0;
};
}
