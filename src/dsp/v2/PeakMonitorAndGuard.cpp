#include "PeakMonitorAndGuard.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
float peakDb(float value) noexcept { return 20 * std::log10(std::max(value, 1e-6f)); }
}
void PeakMonitorAndGuard::prepare(double rate) noexcept
{
    release = -std::expm1(-1 / (rate * 0.04));
    gain = 1;
    beginWindow();
}
void PeakMonitorAndGuard::beginWindow() noexcept { prePeak = postPeak = 0; }
void PeakMonitorAndGuard::decayWindow(double elapsedSeconds) noexcept
{
    const float factor = static_cast<float>(std::exp(-std::max(0.0, elapsedSeconds) / 0.35));
    prePeak *= factor;
    postPeak *= factor;
}
float PeakMonitorAndGuard::sumPeakDb() const noexcept { return peakDb(postPeak); }
float PeakMonitorAndGuard::peakDeltaDb() const noexcept { return peakDb(postPeak) - peakDb(prePeak); }
void PeakMonitorAndGuard::process(float* bass, const float* dry, int channels, float kick, bool enabled) noexcept
{
    constexpr double knee = 0.707945784384138;
    constexpr double ceiling = 0.966050878989813;
    constexpr double span = ceiling - knee;
    const double kickPeak = std::abs(double(kick));
    // Each channel contributes a maximum safe common bass gain. For a
    // cancelling channel that already fits inside ±|kick|, any gain in
    // [0, 1] stays inside that interval (a convex blend with kick alone).
    double upper = 1;
    for (int ch = 0; ch < channels; ++ch)
    {
        prePeak = std::max(prePeak, std::abs(dry[ch] + kick));
        const double sum = double(bass[ch]) + kick;
        const double peak = std::abs(sum);
        if (enabled && peak > kickPeak && peak > knee)
        {
            // The kick is immutable. If it alone exceeds the soft limit,
            // the best feasible bound is the kick's magnitude.
            const double target = std::max(kickPeak, knee - span * std::expm1(-(peak - knee) / span));
            const double signedKick = std::copysign(1.0, sum) * kick;
            upper = std::min(upper, std::clamp((target - signedKick) / std::abs(double(bass[ch])), 0.0, 1.0));
        }
    }
    gain = enabled ? std::min(upper, std::lerp(gain, 1.0, release)) : 1.0;
    for (int ch = 0; ch < channels; ++ch)
    {
        bass[ch] *= static_cast<float>(gain);
        postPeak = std::max(postPeak, std::abs(bass[ch] + kick));
    }
}
}
