#include "KickShapedDucker.h"
#include "DspMath.h"

namespace kicklock::v2
{
void KickShapedDucker::prepare(double sampleRate, int channels)
{
    rate = sampleRate;
    juce::ignoreUnused(channels);
    lowpass = {};
    frequency = 0;
    release = 0; // Coefficients depend on sample rate, even at unchanged release time.
    amount.reset(rate, 0.005);
    amount.setCurrentAndTargetValue(0);
    gain = 1;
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
    amount.setTargetValue(std::clamp(depth, 0.0, 1.0));
    dry.setBypassed(mode == DuckMode::Off);
    lowOnly.setBypassed(mode == DuckMode::LowOnly);
    hz = std::clamp(hz, 80.0, 300.0);
    if (std::abs(frequency - hz) > 1.0e-6)
    {
        frequency = hz;
        const double g = std::tan(detail::pi * std::min(frequency / rate, 0.45));
        coefficient = g / (1 + g);
    }
    ms = std::clamp(ms, 20.0, 300.0);
    if (std::abs(releaseMs - ms) > 1.0e-6 || release <= 0)
    {
        releaseMs = ms;
        // Reach 1% of the previous envelope after the nominal release time.
        release = -std::expm1(std::log(0.01) / (0.001 * rate * releaseMs));
    }
}
double KickShapedDucker::Lowpass::tick(double x, double g) noexcept
{
    const double y = previousOutput + g * (x + previousInput - 2 * previousOutput);
    previousInput = x;
    previousOutput = y;
    return y;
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
    const double reduction = amount.getNextValue() * normEnv * (1 - dryMix);
    gain = static_cast<float>(1 - reduction);
    // Two first-order shelves, each attenuating only the lowpass delta.
    // Their product reaches 1 - reduction at DC, 1 at Nyquist, and never
    // boosts steady-state magnitude (subtracting an LR4 lowpass would boost
    // around its phase reversal). Use the same warm path through transitions.
    const double stage = reduction / (1 + std::sqrt(1 - reduction));
    for (int ch = 0; ch < channels; ++ch)
    {
        const double x = bass[ch];
        const double lo1 = lowpass[ch][0].tick(x, coefficient);
        const double lo2 = lowpass[ch][1].tick(x - stage * lo1, coefficient);
        if (reduction > 0)
            bass[ch] = static_cast<float>(x - std::lerp(reduction * x, stage * (lo1 + lo2), double(lowMix)));
    }
}
}
