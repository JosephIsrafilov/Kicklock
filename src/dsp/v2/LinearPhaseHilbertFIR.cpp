#include "LinearPhaseHilbertFIR.h"
#include "DspMath.h"

namespace kicklock::v2
{
void LinearPhaseHilbertFIR::prepare(double sampleRate, int count)
{
    channels = std::clamp(count, 1, 2);
    latency = detail::hilbertLatency(sampleRate);
    std::vector<float> kernel(static_cast<std::size_t>(2 * latency + 1));
    for (int k = 1; k <= latency; k += 2)
    {
        const auto tap = static_cast<float>(2.0 * detail::kaiser(k, latency) / (detail::pi * k));
        kernel[latency + k] = tap;
        kernel[latency - k] = -tap;
    }
    convolution.prepare(channels, kernel);
    for (int ch = 0; ch < channels; ++ch)
        delay[ch].resize(static_cast<std::size_t>(latency));
    reset();
}

void LinearPhaseHilbertFIR::reset() noexcept
{
    convolution.reset();
    position = 0;
    for (auto& line : delay)
        std::fill(line.begin(), line.end(), 0.0f);
}

void LinearPhaseHilbertFIR::feedSampleOnly(const float* const* input) noexcept
{
    for (int ch = 0; ch < channels; ++ch)
    {
        delay[ch][position] = input[ch][0];
        convolution.feedSampleOnly(ch, input[ch][0]);
    }
    if (++position == latency)
        position = 0;
}

void LinearPhaseHilbertFIR::process(const float* const* input, float* const* inPhase,
                                   float* const* quadrature, int frames) noexcept
{
    for (int i = 0; i < frames; ++i)
    {
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto x = input[ch][i];
            inPhase[ch][i] = delay[ch][position];
            delay[ch][position] = x;
            quadrature[ch][i] = convolution.processSample(ch, x);
        }
        if (++position == latency)
            position = 0;
    }
}
}
