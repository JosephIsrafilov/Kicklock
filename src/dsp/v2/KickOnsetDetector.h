#pragma once

namespace kicklock::v2
{
class KickOnsetDetector
{
public:
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setParameters(double thresholdDb, double retriggerMs) noexcept;
    bool processSample(double left, double right) noexcept;

private:
    double rate = 48000;
    double attack = 0, release = 0, slow = 0;
    double fastLevel = 0, slowLevel = 0;
    double threshold = 0.03, onsetRatio = 1.35;
    double lastThresholdDb = -1000.0;
    double lastRetriggerMs = -1.0;
    double previousLeft = 0, previousRight = 0;
    double edge = 0, edgeReference = 0, edgeAttack = 0, edgeRelease = 0, edgeSlow = 0;
    int hold = 0, remaining = 0;
    bool wasAbove = false;
};
}
