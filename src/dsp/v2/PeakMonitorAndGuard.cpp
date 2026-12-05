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
    gain = {1, 1};
    beginWindow();
}
void PeakMonitorAndGuard::beginWindow() noexcept { prePeak = postPeak = 0; }
float PeakMonitorAndGuard::sumPeakDb() const noexcept { return peakDb(postPeak); }
float PeakMonitorAndGuard::peakDeltaDb() const noexcept { return peakDb(postPeak) - peakDb(prePeak); }
void PeakMonitorAndGuard::process(float* bass, const float* dry, int channels, float kick, bool enabled) noexcept
{
    constexpr double knee = 0.707945784384138;
    constexpr double ceiling = 0.966050878989813;
    constexpr double span = ceiling - knee;
    const double kickPeak = std::abs(double(kick));
    for (int ch = 0; ch < channels; ++ch)
    {
        prePeak = std::max(prePeak, std::abs(dry[ch] + kick));
        const double sum = double(bass[ch]) + kick;
        const double peak = std::abs(sum);
        if (enabled && peak > kickPeak && peak > knee)
        {
            const double targetPeak = knee - span * std::expm1(-(peak - knee) / span);
            // The sign of bass equals the sign of sum in this branch. If the
            // kick alone is already too loud, never try to cancel it with bass.
            const double signedKick = std::copysign(1.0, sum) * kick;
            const double bassMagnitude = std::abs(double(bass[ch]));
            const double upper = std::clamp((targetPeak - signedKick) / bassMagnitude, 0.0, 1.0);
            const double lower = std::clamp((-targetPeak - signedKick) / bassMagnitude, 0.0, upper);
            gain[ch] = std::clamp(std::lerp(gain[ch], upper, release), lower, upper);
            bass[ch] *= static_cast<float>(gain[ch]);
        }
        else
        {
            // Never attenuate bass that is silent or reducing the kick peak.
            gain[ch] = enabled ? std::lerp(gain[ch], 1.0, release) : 1.0;
        }
        postPeak = std::max(postPeak, std::abs(bass[ch] + kick));
    }
}
}
