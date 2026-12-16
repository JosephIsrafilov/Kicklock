#pragma once

namespace kicklock::v2
{
class ClicklessBypass
{
public:
    void prepare(double rate, double fadeMs = 10) noexcept;
    void setBypassed(bool bypassed) noexcept;
    void reset(bool bypassed = false) noexcept;
    float nextMix() noexcept;
    static float process(float wet, float dry, float mix) noexcept;
private:
    int length = 1, position = 1;
    float from = 0, current = 0, target = 0;
};
}
