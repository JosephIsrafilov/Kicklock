#include "KickOnsetDetector.h"
#include <algorithm>
#include <cmath>

namespace kicklock::v2
{
void KickOnsetDetector::prepare(double sampleRate) noexcept
{
    rate = sampleRate;
    attack = -std::expm1(-1 / (rate * 0.0005));
    release = -std::expm1(-1 / (rate * 0.005));
    slow = -std::expm1(-1 / (rate * 0.025));
    fastAttack = -std::expm1(-1 / (rate * 0.001));
    slowAttack = -std::expm1(-1 / (rate * 0.050));
    sharedRelease = -std::expm1(-1 / (rate * 0.010));
    setParameters(-30, 100);
    reset();
}

void KickOnsetDetector::reset() noexcept
{
    fastLevel = slowLevel = 0;
    remaining = 0;
    wasAbove = false;
}

void KickOnsetDetector::setParameters(double thresholdDb, double retriggerMs) noexcept
{
    threshold = std::pow(10.0, std::clamp(thresholdDb, -48.0, 0.0) / 20);
    hold = static_cast<int>(std::lround(rate * std::clamp(retriggerMs, 20.0, 1000.0) / 1000));
}

bool KickOnsetDetector::processSample(double left, double right, bool relative, bool smart) noexcept
{
    const double level = std::abs(0.5 * (left + right));
    const auto fastCoeff = level > fastLevel ? (relative ? fastAttack : attack) : (relative ? sharedRelease : release);
    const auto slowCoeff = relative ? (level > slowLevel ? slowAttack : sharedRelease) : slow;
    fastLevel += fastCoeff * (level - fastLevel);
    slowLevel += slowCoeff * (level - slowLevel);
    if (remaining > 0)
        --remaining;
    // Energy 16 measures transient contrast, not absolute kick amplitude.
    const bool above = relative ? level > 1e-6 && fastLevel > 100 * threshold * (slowLevel + 1e-12)
                                : fastLevel >= threshold && fastLevel > (smart ? 2.0 : 1.5) * slowLevel;
    const bool trigger = above && !wasAbove && remaining == 0;
    wasAbove = above;
    if (trigger)
        remaining = hold;
    return trigger;
}
}
