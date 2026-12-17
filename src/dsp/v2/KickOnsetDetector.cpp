#include "KickOnsetDetector.h"
#include <algorithm>
#include <cmath>

namespace kicklock::v2
{
void KickOnsetDetector::prepare(double sampleRate) noexcept
{
    rate = sampleRate;
    attack = -std::expm1(-1 / (rate * 0.0005));
    edgeAttack = -std::expm1(-1 / (rate * 0.0002));
    edgeRelease = -std::expm1(-1 / (rate * 0.010));
    edgeSlow = -std::expm1(-1 / (rate * 0.008));
    lastRetriggerMs = -1; // The cached hold is in samples.
    setParameters(-30, 100);
    reset();
}

void KickOnsetDetector::reset() noexcept
{
    fastLevel = slowLevel = 0;
    previousLeft = previousRight = edge = edgeReference = 0;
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
    // Short retrigger settings need less contrast: the reference envelope
    // has little time to decay between successive strokes of a roll.
    const auto normal = std::clamp((clampedMs - 40.0) / 40.0, 0.0, 1.0);
    onsetRatio = std::lerp(1.15, 1.35, normal);
    // Bridge waveform troughs and recover the reference sooner for rolls.
    release = -std::expm1(-1 / (rate * std::lerp(0.010, 0.005, normal)));
    slow = -std::expm1(-1 / (rate * std::lerp(0.008, 0.025, normal)));
    hold = static_cast<int>(std::lround(rate * clampedMs / 1000));
}

bool KickOnsetDetector::processSample(double left, double right) noexcept
{
    // Detect physical kick energy; the phase estimator independently validates the mid reference.
    const double level = std::max(std::abs(left), std::abs(right));
    fastLevel += (level > fastLevel ? attack : release) * (level - fastLevel);
    // Use the same envelope for both timescales. Comparing a peak follower
    // against rectified audio makes individual cycles retrigger long kicks.
    slowLevel += slow * (fastLevel - slowLevel);
    if (remaining > 0)
        --remaining;
    // At short retrigger times, confirm closely spaced hits with an increase
    // in transient energy. A loud low-frequency tail alone is insufficient.
    const double delta = std::max(std::abs(left - previousLeft), std::abs(right - previousRight));
    previousLeft = left;
    previousRight = right;
    edge += (delta > edge ? edgeAttack : edgeRelease) * (delta - edge);
    edgeReference += edgeSlow * (edge - edgeReference);
    const bool fresh = lastRetriggerMs >= 80 || slowLevel < 0.5 * threshold || edge > 1.25 * edgeReference;
    const bool above = fastLevel >= threshold && fastLevel > onsetRatio * slowLevel && fresh;
    const bool trigger = above && !wasAbove && remaining == 0;
    wasAbove = above;
    if (trigger)
        remaining = hold;
    return trigger;
}
}
