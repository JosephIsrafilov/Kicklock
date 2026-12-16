#include "KickShapedDucker.h"
#include "DspMath.h"

namespace kicklock::v2
{
void KickShapedDucker::prepare(double sampleRate, int channels)
{
    rate = sampleRate;
    crossover.prepare({rate, 1, static_cast<juce::uint32>(channels)});
    dry.prepare(rate);
    dry.reset(true);
    lowOnly.prepare(rate);
    envelope = 0;
    peakTracker = 0;
    attack = -std::expm1(-1 / (0.00075 * rate));
    peakRelease = std::exp(-1.0 / (1.8 * rate));
    setParameters(DuckMode::Off, 0, 140, 90);
}
void KickShapedDucker::setParameters(DuckMode mode, double depth, double hz, double ms) noexcept
{
    amount = std::clamp(depth, 0.0, 1.0);
    dry.setBypassed(mode == DuckMode::Off);
    lowOnly.setBypassed(mode == DuckMode::LowOnly);
    hz = std::clamp(hz, 80.0, 300.0);
    if (std::abs(frequency - hz) > 1.0e-6)
    {
        frequency = hz;
        crossover.setCutoffFrequency(std::min(frequency, rate * 0.45));
    }
    ms = std::clamp(ms, 20.0, 300.0);
    if (std::abs(releaseMs - ms) > 1.0e-6 || release <= 0)
    {
        releaseMs = ms;
        // Reach 1% of the previous envelope after the nominal release time.
        release = -std::expm1(std::log(0.01) / (0.001 * rate * releaseMs));
    }
}
void KickShapedDucker::process(float* bass, int channels, float kick) noexcept
{
    // Auto-normalize the kick envelope against its recent peak (~1.8 s release,
    // floored at -24 dBFS so silence/noise never inflates ducking depth).
    constexpr double minRef = 0.06309573444801933;
    const double level = std::abs(static_cast<double>(kick));
    peakTracker = std::max(level, peakTracker * peakRelease);
    envelope += (level > envelope ? attack : release) * (level - envelope);
    const double normEnv = std::clamp(envelope / std::max(peakTracker, minRef), 0.0, 1.0);

    const float dryMix = dry.nextMix();
    const float lowMix = lowOnly.nextMix();
    const double wetGain = 1.0 - amount * normEnv;
    gain = static_cast<float>(std::lerp(wetGain, 1.0, double(dryMix)));
    for (int ch = 0; ch < channels; ++ch)
    {
        const double x = bass[ch];
        double lo = 0, hi = 0;
        crossover.processSample(ch, x, lo, hi);
        if (dryMix < 1 && amount > 0)
            bass[ch] = static_cast<float>(std::lerp(
                std::lerp(wetGain * x, wetGain * lo + hi, double(lowMix)), x, double(dryMix)));
    }
}
}
