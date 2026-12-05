#pragma once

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
    double gain = 1, attack = 0, release = 0;
};
}
