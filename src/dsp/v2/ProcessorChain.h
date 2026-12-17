#pragma once

#include "FactoryPresets.h"
#include "PhaseAlignmentEngine.h"
#include "KickShapedDucker.h"
#include "SubMonoProcessor.h"
#include "PeakMonitorAndGuard.h"
#include "ScopeFrame.h"
#include "HitReadout.h"
#include "ScopeTriggerQueue.h"
#include "TripleBuffer.h"
#include <mutex>

namespace kicklock::v2
{
class ProcessorChain final : private juce::Timer, private juce::Thread
{
public:
    struct Manual
    {
        float delayMs, frequency, q, crossoverHz;
        int stages;
        bool polarity, allpass, crossover;
    };
    struct Frame
    {
        std::array<float, 2> bass {};
        float dry = 0, processed = 0, kick = 0;
        bool present = false;
    };

    explicit ProcessorChain(juce::AudioProcessor& owner);
    ~ProcessorChain() override;
    void bind(juce::AudioProcessorValueTreeState& state);
    void prepare(double rate, int channels);
    void stop() noexcept;
    enum class Transport { Unknown, Stopped, Playing };
    void beginBlock(double bpm, bool hostBypass, Manual manual, Transport transport) noexcept;
    Transport transportState() const noexcept { return hostTransport.load(std::memory_order_acquire); }
    bool latencyChangePending() const noexcept;
    Frame process(const float* bass, float kickLeft, float kickRight, bool sidechain) noexcept;
    int latency() const noexcept { return activeLatency.load(std::memory_order_relaxed); }
    void syncHostLatency();
    void triggerAutoAlignOnce() noexcept { autoAlign.store(true, std::memory_order_release); }
    bool readCompleted(ScopeFrame& frame) noexcept { return completed.read(frame); }
    bool readScope(ScopeFrame& frame) noexcept { return scope.read(frame); }
    bool readSpectrum(SpectrumFrame& frame) noexcept { return spectrum.read(frame); }
    void setSpectrumEnabled(bool enable) noexcept { spectrumRequested.store(enable, std::memory_order_relaxed); }

private:
    struct Allpass
    {
        double z1 = 0, z2 = 0;
        double tick(double x, const std::array<double, 5>& coefficients) noexcept;
    };
    struct ScopeSample { float kick, dry, wet, gain; };
    void timerCallback() override;
    void run() override;
    void updateControls() noexcept;
    void storeScope(ScopeSample sample, bool present) noexcept;
    void publishScope(bool present, bool triggerLocked) noexcept;

    juce::AudioProcessor& processor;
    std::array<PhaseAlignmentEngine, 3> engines;
    std::array<std::atomic<float>*, ParamCount> parameters {};
    std::array<juce::SmoothedValue<float>, ParamCount> smoothed;
    ParameterValues controls = parameterDefaults;
    KickShapedDucker ducker;
    SubMonoProcessor mono;
    PeakMonitorAndGuard peak;
    ClicklessBypass bypass, polarityFade, allpassFade;
    juce::SmoothedValue<double> manualDelay;
    juce::SmoothedValue<float> smoothAllpassFreq, smoothRotatorQ, smoothCrossoverFreq;
    juce::dsp::LinkwitzRileyFilter<double> manualLow, nominalLow;
    std::array<std::array<Allpass, 4>, 2> rotation {};
    std::array<double, 5> coefficients {1, 0, 0, 0, 0};
    std::array<std::vector<float>, 2> dryLines, manualLines, advanceLines;
    Manual overrides {};
    double rate = 48000, tempo = 120, scopeClock = 0;
    int channels = 0, mode = 0, controlCountdown = 0, write = 0, manualWrite = 0;
    int hold = 0, seenHits = 0, scopeWrite = 0, captureWrite = 0;
    int scopeTicks = 0, publishCountdown = 1, ticksSincePublish = 0;
    int latencyFadePos = 1, latencyFadeLen = 1;
    float configuredManualCrossover = 0, lastAllpassFreq = -1, lastRotatorQ = -1;
    bool forcedBypass = false, capturing = false, manualFiltersSeeded = false;
    std::uint64_t sequence = 0;
    std::uint32_t hitSequence = 0, triggerSeq = 0;
    std::int64_t reportedDecision = -1;
    std::array<std::int64_t, 8> clashOnsets {};
    std::atomic<int> activeLatency {0};
    std::atomic<int> advertisedMode {0}, activeMode {0};
    std::atomic<Transport> hostTransport {Transport::Unknown};
    std::atomic<bool> autoAlign {false};
    std::array<ScopeSample, kScopeSamples> scopeRing {};
    ScopeFrame capture {};
    TripleBuffer<ScopeFrame> scope, completed;
    ScopeTriggerQueue triggers;
    HitReadout readout;
    bool busConnected = false;
    TripleBuffer<SpectrumFrame> spectrum;
    SpectrumFrame spectrumCapture {};
    std::atomic<bool> spectrumRequested {false};
    bool captureSpectrum = false;
    int spectrumWrite = 0, detectedHold = 0;
    using TaperBasis = SubTaperAllPassFIR::Basis;
    std::mutex timerMutex;
    juce::WaitableEvent taperChanged;
    std::atomic<TaperBasis*> pendingTaper {nullptr}, retiredTaper {nullptr};
    float initialTaper = 120;
    std::atomic<float> requestedTaper {120};
};
}
