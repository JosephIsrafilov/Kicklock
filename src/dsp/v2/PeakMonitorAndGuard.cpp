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
    attack = -std::expm1(-1 / (rate * 0.0002));
    release = -std::expm1(-1 / (rate * 0.04));
    gain = 1;
    beginWindow();
}
void PeakMonitorAndGuard::beginWindow() noexcept { prePeak = postPeak = 0; }
float PeakMonitorAndGuard::sumPeakDb() const noexcept { return peakDb(postPeak); }
float PeakMonitorAndGuard::peakDeltaDb() const noexcept { return peakDb(postPeak) - peakDb(prePeak); }
void PeakMonitorAndGuard::process(float* bass, const float* dry, int channels, float kick, bool enabled) noexcept
{
    double peak = 0;
    for (int ch = 0; ch < channels; ++ch)
    {
        prePeak = std::max(prePeak, std::abs(dry[ch] + kick));
        peak = std::max(peak, std::abs(double(bass[ch]) + kick));
    }
    postPeak = std::max(postPeak, static_cast<float>(peak));
    constexpr double knee = 0.707945784384138;
    constexpr double ceiling = 0.966050878989813;
    if (!enabled)
    {
        gain = 1;
        return;
    }
    const double span = ceiling - knee;
    const double targetPeak = peak <= knee ? peak : knee - span * std::expm1(-(peak - knee) / span);
    const double target = peak > 0 ? targetPeak / peak : 1;
    gain += (target < gain ? attack : release) * (target - gain);
    const double applied = peak > ceiling ? std::min(gain, ceiling / peak) : gain;
    if (applied < 1)
        for (int ch = 0; ch < channels; ++ch)
            bass[ch] = static_cast<float>((double(bass[ch]) + kick) * applied - kick);
}
}
