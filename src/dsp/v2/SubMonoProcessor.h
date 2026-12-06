#pragma once

#include "ClicklessBypass.h"
#include <array>

namespace kicklock::v2
{
class SubMonoProcessor
{
public:
    void prepare(double rate) noexcept;
    void setParameters(bool enabled, double hz) noexcept;
    void process(float* bass, int channels) noexcept;
private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process(double x) noexcept;
    };
    std::array<Biquad, 2> sideFilters {};
    ClicklessBypass mix;
    double rate = 48000, frequency = 0;
};
}
