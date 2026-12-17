#pragma once

#include "AnalyticPhaseEstimator.h"
#include "ClicklessBypass.h"
#include "DualBranchCrossfader.h"
#include "EllipticHilbertIIR.h"
#include "KickOnsetDetector.h"
#include "LinearPhaseHilbertFIR.h"
#include "MusicalTime.h"
#include "SubTaperAllPass.h"
#include <cstdint>

namespace kicklock::v2
{
class PhaseAlignmentEngine
{
public:
    enum class LatencyMode { Studio, Short, Live };
    enum class AlignMode { PerHit, Follow, Static };
    enum class RotationMode { Full, SubTaper, Light };
    enum class AutoAlignStatus { Idle, Collecting, Complete };
    struct Settings
    {
        AlignMode align = AlignMode::PerHit;
        RotationMode rotation = RotationMode::Full;
        double manualPhaseOffsetDeg = 0;
        double thresholdDb = -30;
        double retriggerMs = 100;
        double optimizeAtMs = 36;
        double bpm = 120;
        double taperReferenceScale = 1;
        MusicalTime::Unit retriggerUnit = MusicalTime::Unit::Ms;
        MusicalTime::Unit optimizeUnit = MusicalTime::Unit::Ms;
    };
    struct Telemetry
    {
        double angleRadians = 0;
        double foundRadians = 0;
        double coherence = 0;
        double dominantHz = 60;
        double lastAcceptedAngle = 0, lastAcceptedCoherence = 0;
        int validHits = 0;
        int detectedHits = 0;
        int autoAlignHits = 0;
        AutoAlignStatus autoAlign = AutoAlignStatus::Idle;
        std::int64_t lastOnset = -1;
        std::int64_t lastDecision = -1;
        std::int64_t lastDecidedOnset = -1;
        bool alignmentValid = false;
        bool alignmentRejected = false;
        bool wideKick = false;
    };

    static constexpr double liveBodyStartMs = 3.5;
    static constexpr double liveBodyEndMs = 23;
    static constexpr double liveBodyRampMs = 3.5;
    static constexpr double liveFadeMs = 8.0;
    void prepare(double sampleRate, int channels, LatencyMode mode, double taperHz = 120);
    void setBassAdvance(double count) noexcept { bassAdvance = count; }
    double getBassAdvance() const noexcept { return renderedAdvance; }
    void transitionTaperBasis(SubTaperAllPassFIR::Basis& basis) noexcept { studioTaper.transitionToBasis(basis); }
    void reset() noexcept;
    // Control methods and telemetry belong to the processing thread.
    void setSettings(Settings settings) noexcept;
    void triggerAutoAlignOnce() noexcept;
    int getLatencySamples() const noexcept { return latency; }
    const Telemetry& getTelemetry() const noexcept { return telemetry; }

    // Detection follows channel peak; alignment and summed audition use the
    // stereo mid only. The optional delayed peak drives ducking even for L = -R.
    // Null kick pointers mean silence, and bass can be in-place.
    void process(const float* const* bass, const float* kickLeft, const float* kickRight,
                 float* const* output, float* alignedKick, int frames, float* alignedKickPeak = nullptr) noexcept;

private:
    struct Event
    {
        std::int64_t onset = 0;
        std::int64_t end = 0;
        int width = 0;
        int hannOffset = 0;
        int hannWidth = 0;
        AnalyticPhaseEstimator::Accumulator sums;
        double midEnergy = 0, sideEnergy = 0, rawCross = 0, rawBassEnergy = 0, inputEnergy = 0;
    };
    using LowPass = AnalyticPhaseEstimator::LowPass;
    using Sums = AnalyticPhaseEstimator::Accumulator;
    using Estimate = AnalyticPhaseEstimator::Result;

    int samples(double ms) const noexcept;
    void applyAngle() noexcept;
    void detect(double left, double right) noexcept;
    void collect(double kick, double side, double inputMid, double rawBass, double bassI, double bassQ) noexcept;
    void schedulePerHit(std::int64_t onset, const Estimate& estimate) noexcept;
    void renderPerHit() noexcept;
    void applyPerHitEstimate(std::int64_t onset, const Estimate&) noexcept;
    void protectLightPolarity(const Event& event, Estimate& estimate) const noexcept;
    void accept(const Estimate& estimate, const Sums& sums) noexcept;
    void follow(double kick, double side, double rawBass, double bassI, double bassQ) noexcept;
    void processFrame(const float* const* bass, double left, double right,
                      float* const* output, float* alignedKick, float* alignedKickPeak, int frame) noexcept;
    double manualRadians() const noexcept;
    bool usesIir() const noexcept { return mode == LatencyMode::Live; }

    Settings settings;
    Telemetry telemetry;
    LatencyMode mode = LatencyMode::Live;
    KickOnsetDetector detector;
    AnalyticPhaseEstimator estimator;
    LinearPhaseHilbertFIR hilbertFir;
    EllipticHilbertIIR hilbertIir;
    SubTaperAllPassFIR studioTaper;
    LiveSubTaperAllPass liveTaper;
    DualBranchCrossfader crossfader, livePolarity;
    ClicklessBypass taperMix, liveIirMix;
    LowPass kickLow, sideLow, bassLow, iLow, qLow;
    Sums followSums, autoSums;
    std::array<Event, 8> pending {};
    struct RenderEvent { std::int64_t onset, start; Estimate estimate; };
    std::array<RenderEvent, 8> upcoming {};
    int eventCount = 0, renderCount = 0, perHitHold = 0, prerollFade = 0, attackHold = 0;
    RenderEvent protectedHit {-1, -1, {}};
    std::int64_t correctionExpires = -1, lastRenderedOnset = -1;
    bool learnedValid = false;
    double followSideEnergy = 0, followRawCross = 0, followRawBassEnergy = 0;
    std::array<std::vector<float>, 2> bassDelay;
    std::vector<double> kickDelay, kickPeakDelay, kickLowDelay, sideLowDelay, bassHistory, kickHistory, orderedBass, orderedKick;
    std::int64_t clock = 0, lastFollow = 0;
    double rate = 48000, learnedAngle = 0, followAlpha = 0, optimizeMs = 36;
    double bassAdvance = 0, renderedAdvance = 0;
    int retrigger = 0, latency = 0, channels = 0, hilbertInputDelay = 0, taperInputDelay = 0;
    bool inverted = false;
    double appliedAngle = 0, appliedHz = 60;
    RotationMode appliedRotation = RotationMode::Full;
};
}
