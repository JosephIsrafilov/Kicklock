#pragma once

#include <array>

namespace kicklock::v2
{
class PeakMonitorAndGuard
{
public:
    void prepare(double rate) noexcept;
    void beginWindow() noexcept;
    void process(float* bass, const float* dry, int channels, float kick, bool enabled) noexcept;
    float sumPeakDb() const noexcept;
    float peakDeltaDb() const noexcept;
    bool overZeroDb() const noexcept { return postPeak > 1; }
private:
    float prePeak = 0, postPeak = 0;
    std::array<double, 2> gain {1, 1};
    double release = 0;
};
}
