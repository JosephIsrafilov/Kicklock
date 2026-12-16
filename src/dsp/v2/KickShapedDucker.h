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
    juce::dsp::LinkwitzRileyFilter<double> crossover;
    ClicklessBypass dry, lowOnly;
    double rate = 48000, envelope = 0, attack = 0, release = 0, amount = 0;
    double peakTracker = 0, peakRelease = 1;
    double releaseMs = 0, frequency = 0;
    float gain = 1;
};
}
