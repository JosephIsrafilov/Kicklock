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
    lastRetriggerMs = -1; // The cached hold is in samples.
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
    const double clampedDb = std::clamp(thresholdDb, -48.0, 0.0);
    const double clampedMs = std::clamp(retriggerMs, 20.0, 1000.0);
    if (std::abs(clampedDb - lastThresholdDb) <= 1.0e-9 && std::abs(clampedMs - lastRetriggerMs) <= 1.0e-9)
        return;
    lastThresholdDb = clampedDb;
    lastRetriggerMs = clampedMs;
    threshold = std::pow(10.0, clampedDb / 20);
    hold = static_cast<int>(std::lround(rate * clampedMs / 1000));
}

bool KickOnsetDetector::processSample(double left, double right) noexcept
{
    // Detect physical kick energy; the phase estimator independently validates the mid reference.
    const double level = std::max(std::abs(left), std::abs(right));
    fastLevel += (level > fastLevel ? attack : release) * (level - fastLevel);
    slowLevel += slow * (level - slowLevel);
    if (remaining > 0)
        --remaining;
    const bool above = fastLevel >= threshold && (fastLevel > 1.35 * slowLevel || slowLevel < 0.5 * threshold);
    const bool trigger = above && !wasAbove && remaining == 0;
    wasAbove = above;
    if (trigger)
        remaining = hold;
    return trigger;
}
}
