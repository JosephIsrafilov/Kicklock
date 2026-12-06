#include "SubMonoProcessor.h"
#include "DspMath.h"

namespace kicklock::v2
{
double SubMonoProcessor::Biquad::process(double x) noexcept
{
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
}
void SubMonoProcessor::prepare(double sampleRate) noexcept
{
    rate = sampleRate;
    sideFilters = {};
    mix.prepare(rate);
    frequency = 0;
    setParameters(false, 100);
}
void SubMonoProcessor::setParameters(bool enabled, double hz) noexcept
{
    mix.setBypassed(enabled);
    hz = std::clamp(hz, 60.0, 160.0);
    if (frequency == hz)
        return;
    frequency = hz;
    const double omega = 2 * detail::pi * std::min(hz, rate * 0.45) / rate;
    const double cosine = std::cos(omega);
    constexpr std::array q {0.541196100146197, 1.306562964876377};
    for (std::size_t i = 0; i < q.size(); ++i)
    {
        auto& s = sideFilters[i];
        const double alpha = std::sin(omega) / (2 * q[i]);
        const double scale = 1 / (1 + alpha);
        s.b0 = s.b2 = (1 + cosine) * 0.5 * scale;
        s.b1 = -2 * s.b0;
        s.a1 = -2 * cosine * scale;
        s.a2 = (1 - alpha) * scale;
    }
}
void SubMonoProcessor::process(float* bass, int channels) noexcept
{
    if (channels < 2)
        return;
    const double l = bass[0], r = bass[1];
    const double side = (l - r) * 0.5;
    double filtered = side;
    for (auto& section : sideFilters)
        filtered = section.process(filtered);
    const float wet = mix.nextMix();
    if (wet > 0)
    {
        const double correction = wet * (filtered - side);
        bass[0] = static_cast<float>(l + correction);
        bass[1] = static_cast<float>(r - correction);
    }
}
}
