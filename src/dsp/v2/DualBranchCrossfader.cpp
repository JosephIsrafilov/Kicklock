#include "DualBranchCrossfader.h"
#include "DspMath.h"

namespace kicklock::v2
{
void DualBranchCrossfader::prepare(double rate, int count, double fadeMs) noexcept
{
    channels = std::clamp(count, 1, 2);
    normalLength = detail::fadeLength(rate, fadeMs);
    arcLength = detail::fadeLength(rate, 10);
    reset();
}

DualBranchCrossfader::Vector DualBranchCrossfader::vectorFor(double radians, Mode mode) noexcept
{
    if (! std::isfinite(radians))
        radians = 0;
    const double cosine = std::cos(radians);
    return mode == Mode::light ? Vector { cosine < 0 ? -1.0 : 1.0, 0 }
                               : Vector { cosine, std::sin(radians) };
}

void DualBranchCrossfader::reset(double radians, Mode mode) noexcept
{
    arc = false;
    length = normalLength;
    from = to = vectorFor(radians, mode);
    initialSlope = {0, 0};
    position = length;
}

DualBranchCrossfader::Vector DualBranchCrossfader::currentVector() const noexcept
{
    const double u = static_cast<double>(position) / length;
    if (arc)
    {
        const double angle = startAngle + turn * u * u * (3 - 2 * u);
        return {std::cos(angle), std::sin(angle)};
    }
    const double alpha = detail::raisedCosine(u);
    const double carry = u * (1 - u) * (1 - u) * length;
    return { std::lerp(from.cosine, to.cosine, alpha) + carry * initialSlope.cosine,
             std::lerp(from.sine, to.sine, alpha) + carry * initialSlope.sine };
}

void DualBranchCrossfader::setPhase(double radians, Mode mode) noexcept
{
    const auto target = vectorFor(radians, mode);
    if (target.cosine == to.cosine && target.sine == to.sine)
        return;
    const auto base = currentVector();
    const double u = static_cast<double>(position) / length;
    const double alphaSlope = 0.5 * detail::pi * std::sin(detail::pi * u) / length;
    const double carrySlope = (1 - u) * (1 - 3 * u);
    // Preserve the outgoing gain derivative as well as its value. The short
    // correction vanishes with zero slope at the end of the new raised cosine.
    initialSlope = position == length ? Vector {0, 0}
        : Vector { (to.cosine - from.cosine) * alphaSlope + carrySlope * initialSlope.cosine,
                   (to.sine - from.sine) * alphaSlope + carrySlope * initialSlope.sine };
    // Turn around the unit circle instead of fading through zero at 180 degrees.
    // Finish an interrupted linear blend without snapping its gain to unity.
    arc = mode == Mode::arc && (arc || position == length);
    length = arc ? arcLength : normalLength;
    if (arc)
    {
        startAngle = std::atan2(base.sine, base.cosine);
        turn = std::remainder(radians - startAngle, 2 * detail::pi);
    }
    from = base;
    to = target;
    position = 0;
}

void DualBranchCrossfader::process(const float* const* inPhase, const float* const* quadrature,
                                  float* const* output, int frames) noexcept
{
    for (int i = 0; i < frames; ++i)
    {
        const auto gain = position == length ? to : currentVector();
        for (int ch = 0; ch < channels; ++ch)
            output[ch][i] = gain.cosine == 1 && gain.sine == 0 ? inPhase[ch][i]
                : static_cast<float>(inPhase[ch][i] * gain.cosine
                    - (quadrature == nullptr ? 0 : quadrature[ch][i] * gain.sine));
        if (position < length)
            ++position;
    }
}
}
