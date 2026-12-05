#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

namespace kicklock::v2::detail
{
inline constexpr double pi = std::numbers::pi;

inline int choiceIndex(float value, int maxIndex) noexcept
{
    // Bound the input before lround as well, to keep NaN/overflow out of it.
    if (std::isnan(value))
        return 0;
    return static_cast<int>(std::lround(std::clamp(value, 0.0f, static_cast<float>(maxIndex))));
}

inline double besselI0(double x) noexcept
{
    double sum = 1;
    double term = 1;
    for (int k = 1; k <= 24; ++k)
    {
        term *= x * x / (4.0 * k * k);
        sum += term;
    }
    return sum;
}

inline double kaiser(int offset, int radius) noexcept
{
    static constexpr double beta = 6;
    constexpr double i0Beta = 67.23440697647798;
    const double x = static_cast<double>(offset) / radius;
    return besselI0(beta * std::sqrt(std::max(0.0, 1 - x * x))) / i0Beta;
}

inline int hilbertLatency(double rate) noexcept
{
    return rate <= 48000 ? 2048 : rate <= 96000 ? 4096 : 8192;
}

inline int fadeLength(double rate, double milliseconds) noexcept
{
    if (! std::isfinite(milliseconds))
        milliseconds = 12;
    return std::max(1, static_cast<int>(std::lround(rate * std::clamp(milliseconds, 8.0, 20.0) / 1000)));
}

inline double raisedCosine(double unit) noexcept
{
    return 0.5 * (1 - std::cos(pi * unit));
}
}
