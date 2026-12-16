#include "ClicklessBypass.h"
#include "DspMath.h"

namespace kicklock::v2
{
void ClicklessBypass::prepare(double rate, double fadeMs) noexcept
{
    length = detail::fadeLength(rate, fadeMs);
    reset();
}
void ClicklessBypass::reset(bool bypassed) noexcept
{
    from = current = target = bypassed ? 1.0f : 0.0f;
    position = length;
}
void ClicklessBypass::setBypassed(bool bypassed) noexcept
{
    const float next = bypassed ? 1.0f : 0.0f;
    if (next != target)
    {
        from = current;
        target = next;
        position = 0;
    }
}
float ClicklessBypass::nextMix() noexcept
{
    if (position < length)
        current = std::lerp(from, target, static_cast<float>(detail::raisedCosine(double(++position) / length)));
    return current;
}
float ClicklessBypass::process(float wet, float dry, float mix) noexcept
{
    return std::lerp(wet, dry, mix);
}
}
