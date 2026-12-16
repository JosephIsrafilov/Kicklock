#pragma once

#include "ClicklessBypass.h"
#include <juce_dsp/juce_dsp.h>

namespace kicklock::v2
{
class KickShapedDucker
{
public:
    enum class DuckMode { Off, Full, LowOnly };
    void prepare(double rate, int channels);
    void setParameters(DuckMode mode, double amount, double crossoverHz, double releaseMs) noexcept;
    void process(float* bass, int channels, float kick) noexcept;
    float getDuckGain() const noexcept { return gain; }
private:
    struct Lowpass
    {
        double previousInput = 0, previousOutput = 0;
        double tick(double x, double g) noexcept;
    };
    std::array<std::array<Lowpass, 2>, 2> lowpass {};
    double coefficient = 0;
    ClicklessBypass dry, lowOnly;
    juce::SmoothedValue<double> amount;
    double rate = 48000, envelope = 0, attack = 0, release = 0;
    double peakTracker = 0, peakRelease = 1;
    double releaseMs = 0, frequency = 0;
    float gain = 1;
};
}
