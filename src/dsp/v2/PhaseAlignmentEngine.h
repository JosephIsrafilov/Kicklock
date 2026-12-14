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
        bool energy16 = false;
        bool smartAuto = false;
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
        int validHits = 0;
        int detectedHits = 0;
        int autoAlignHits = 0;
        AutoAlignStatus autoAlign = AutoAlignStatus::Idle;
        std::int64_t lastOnset = -1;
        std::int64_t lastDecision = -1;
        std::int64_t lastDecidedOnset = -1;
    };

    static constexpr double liveBodyStartMs = 5;
    static constexpr double liveBodyEndMs = 23;
    static constexpr double liveBodyRampMs = 4;
    static constexpr double liveFadeMs = 9;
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

    // Optional stereo kick is downmixed before detection and PDC. Null kick
    // pointers mean silence, and alignedKick may be null. Bass can be in-place.
    void process(const float* const* bass, const float* kickLeft, const float* kickRight,
                 float* const* output, float* alignedKick, int frames) noexcept;

private:
    struct Event
    {
        std::int64_t onset = 0;
        std::int64_t end = 0;
        int width = 0;
        int hannOffset = 0;
        int hannWidth = 0;
        AnalyticPhaseEstimator::Accumulator sums;
        bool energy16 = false;
        std::array<AnalyticPhaseEstimator::Energy16, 2> energy {};
    };
    using LowPass = AnalyticPhaseEstimator::LowPass;
    using Sums = AnalyticPhaseEstimator::Accumulator;
    using Estimate = AnalyticPhaseEstimator::Result;

    int samples(double ms) const noexcept;
    void applyAngle() noexcept;
    void detect(double left, double right) noexcept;
    void collect(double kick, double bassI, double bassQ) noexcept;
    void protectLightPolarity(const Event& event, Estimate& estimate) const noexcept;
    void accept(const Estimate& estimate, const Sums& sums) noexcept;
    void follow(double kick, double bassI, double bassQ) noexcept;
    void processFrame(const float* const* bass, double left, double right,
                      float* const* output, float* alignedKick, int frame) noexcept;
    double manualRadians() const noexcept;
    bool usesEnergy16() const noexcept
    {
        return settings.energy16 && mode == LatencyMode::Studio
            && settings.align == AlignMode::PerHit && settings.rotation == RotationMode::Full;
    }
    bool usesSmartAuto() const noexcept
    {
        return settings.smartAuto && !settings.energy16 && mode == LatencyMode::Studio
            && settings.align == AlignMode::PerHit && settings.rotation == RotationMode::Full;
    }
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
    DualBranchCrossfader crossfader;
    ClicklessBypass taperMix, energyMix;
    struct Pair { float i, q; };
    std::array<std::vector<Pair>, 2> energyDelay;
    LowPass kickLow, bassLow, iLow, qLow;
    Sums followSums, autoSums;
    std::array<Event, 8> pending {};
    int eventCount = 0, smartWindow = 0;
    std::int64_t returnToDry = -1;
    std::array<std::vector<float>, 2> bassDelay;
    std::vector<double> kickDelay, kickLowDelay, bassHistory, kickHistory, orderedBass, orderedKick;
    std::int64_t clock = 0, lastFollow = 0;
    double rate = 48000, learnedAngle = 0, followAlpha = 0, optimizeMs = 36;
    double bassAdvance = 0, renderedAdvance = 0;
    int retrigger = 0, latency = 0, channels = 0, hilbertInputDelay = 0, taperInputDelay = 0;
    bool inverted = false;
    double appliedAngle = 0, appliedHz = 60;
    RotationMode appliedRotation = RotationMode::Full;
};
}
