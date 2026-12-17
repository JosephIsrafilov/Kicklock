#include "ProcessorChain.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
float neutralAtZero(float value) noexcept
{
    // Fused parameter snapping can leave a small residue at the zero step.
    // This is well below either control's smallest non-zero step.
    return std::abs(value) < 1.0e-5f ? 0.0f : value;
}
}

using detail::choiceIndex;
ProcessorChain::ProcessorChain(juce::AudioProcessor& owner) : juce::Thread("KickLock Sub-Taper"), processor(owner) {}
ProcessorChain::~ProcessorChain()
{
    stop();
}

void ProcessorChain::stop() noexcept
{
    stopTimer();
    {
        // stopTimer does not wait for a callback already on the message thread.
        const std::lock_guard lock(timerMutex);
    }
    signalThreadShouldExit();
    taperChanged.signal();
    waitForThreadToExit(-1);
    delete pendingTaper.exchange(nullptr);
    delete retiredTaper.exchange(nullptr);
}

void ProcessorChain::bind(juce::AudioProcessorValueTreeState& state)
{
    for (std::size_t i = 0; i < parameters.size(); ++i)
        parameters[i] = state.getRawParameterValue(parameterIds[i]);
}

void ProcessorChain::prepare(double sampleRate, int count)
{
    stop();

    rate = sampleRate;
    channels = std::clamp(count, 1, 2);
    for (std::size_t i = 0; i < controls.size(); ++i)
    {
        controls[i] = parameters[i]->load(std::memory_order_relaxed);
        smoothed[i].reset(rate, 0.01);
        smoothed[i].setCurrentAndTargetValue(controls[i]);
    }
    for (int i = 0; i < 3; ++i)
        engines[i].prepare(rate, channels, static_cast<PhaseAlignmentEngine::LatencyMode>(i), controls[Taper]);

    initialTaper = controls[Taper];
    requestedTaper.store(initialTaper, std::memory_order_relaxed);
    const auto capacity = static_cast<std::size_t>(engines[0].getLatencySamples() + 1);
    for (auto& line : dryLines)
        line.assign(capacity, 0);
    for (auto* bank : {&manualLines, &advanceLines})
        for (auto& line : *bank)
            line.assign(static_cast<std::size_t>(std::ceil(rate * 0.02)) + 2, 0);
    for (auto* crossover : {&manualLow, &nominalLow})
    {
        crossover->prepare({rate, 1, static_cast<juce::uint32>(channels)});
        crossover->setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
    }
    configuredManualCrossover = 0;
    lastAllpassFreq = lastRotatorQ = -1;
    manualFiltersSeeded = false;
    rotation = {};
    ducker.prepare(rate, channels);
    mono.prepare(rate);
    peak.prepare(rate);
    bypass.prepare(rate);
    bypass.reset(controls[Bypass] > 0.5f);
    polarityFade.prepare(rate);
    allpassFade.prepare(rate);
    manualDelay.reset(rate, 0.015);
    manualDelay.setCurrentAndTargetValue(0);
    smoothAllpassFreq.reset(rate, 0.012);
    smoothRotatorQ.reset(rate, 0.012);
    smoothCrossoverFreq.reset(rate, 0.012);
    latencyFadeLen = detail::fadeLength(rate, 9.0);
    latencyFadePos = latencyFadeLen;
    mode = choiceIndex(controls[Latency], 2);
    advertisedMode.store(mode, std::memory_order_relaxed);
    activeMode.store(mode, std::memory_order_relaxed);
    hostTransport.store(Transport::Unknown, std::memory_order_relaxed);
    activeLatency.store(engines[mode].getLatencySamples(), std::memory_order_release);
    autoAlign.store(false, std::memory_order_relaxed);
    write = manualWrite = hold = seenHits = scopeWrite = captureWrite = scopeTicks = ticksSincePublish = 0;
    publishCountdown = kScopeSamples / 7;
    triggers = {};
    hitSequence = triggerSeq = 0;
    readout = {};
    capture = {};
    capture.validSamples = kScopeSamples;
    reportedDecision = -1;
    clashOnsets.fill(-1);
    scopeRing = {};
    scopeClock = 0;
    spectrumCapture.sampleRate = rate;
    spectrumWrite = detectedHold = 0;
    capturing = false;
    controlCountdown = 0;
    startThread();
    processor.setLatencySamples(latency());
    startTimerHz(50);
}

void ProcessorChain::syncHostLatency()
{
    // Never notify the host from the audio callback. With no transport data
    // there is no safe live switch: prepare() applies the stored selection.
    if (transportState() != Transport::Stopped)
        return;

    const int nextMode = choiceIndex(parameters[Latency]->load(std::memory_order_relaxed), 2);
    if (nextMode == advertisedMode.load(std::memory_order_relaxed))
        return;

    const int nextLatency = engines[nextMode].getLatencySamples();
    processor.setLatencySamples(nextLatency);
    advertisedMode.store(nextMode, std::memory_order_release);
}

bool ProcessorChain::latencyChangePending() const noexcept
{
    const int requested = choiceIndex(parameters[Latency]->load(std::memory_order_relaxed), 2);
    return requested != advertisedMode.load(std::memory_order_acquire)
        || requested != activeMode.load(std::memory_order_acquire);
}

void ProcessorChain::timerCallback()
{
    const std::lock_guard lock(timerMutex);
    syncHostLatency();
    delete retiredTaper.exchange(nullptr, std::memory_order_acq_rel);
    const float target = parameters[Taper]->load(std::memory_order_relaxed);
    if (target != requestedTaper.exchange(target, std::memory_order_relaxed))
        taperChanged.signal();
}

void ProcessorChain::run()
{
    float prepared = initialTaper;
    while (!threadShouldExit())
    {
        taperChanged.wait();
        while (!threadShouldExit())
        {
            const float target = requestedTaper.load(std::memory_order_relaxed);
            if (target == prepared)
                break;
            const auto f2 = std::clamp(double(target) * 2.5, double(target) + 60, 600.0);
            auto basis = std::make_unique<TaperBasis>(
                SubTaperAllPassFIR::buildBasis(rate, target, f2, engines[0].getLatencySamples()));
            if (!threadShouldExit() && target == requestedTaper.load(std::memory_order_relaxed))
            {
                delete pendingTaper.exchange(basis.release(), std::memory_order_acq_rel);
                prepared = target;
            }
        }
    }
}

double ProcessorChain::Allpass::tick(double x, const std::array<double, 5>& c) noexcept
{
    const double y = c[0] * x + z1;
    z1 = c[1] * x - c[3] * y + z2;
    z2 = c[2] * x - c[4] * y;
    return y;
}

void ProcessorChain::beginBlock(double bpm, bool hostBypass, Manual manual, Transport transport) noexcept
{
    hostTransport.store(transport, std::memory_order_release);
    tempo = bpm;
    captureSpectrum = spectrumRequested.load(std::memory_order_relaxed);
    if (!captureSpectrum)
        spectrumWrite = 0;
    forcedBypass = hostBypass;
    overrides = manual;
    if (retiredTaper.load(std::memory_order_acquire) == nullptr)
        if (auto* basis = pendingTaper.exchange(nullptr, std::memory_order_acq_rel))
        {
            engines[0].transitionTaperBasis(*basis);
            retiredTaper.store(basis, std::memory_order_release);
        }
    // An already advertised mode is consumed on the next callback, which
    // may be the first resumed block if the host suspends callbacks at rest.
    const int nextMode = advertisedMode.load(std::memory_order_acquire);
    if (mode != nextMode)
    {
        mode = nextMode;
        engines[mode].reset();
        activeLatency.store(engines[mode].getLatencySamples(), std::memory_order_release);
        activeMode.store(mode, std::memory_order_release);
        for (auto* bank : {&manualLines, &advanceLines})
            for (auto& line : *bank)
                std::fill(line.begin(), line.end(), 0);
        triggers = {};
        hold = detectedHold = seenHits = 0;
        readout = {};
        scopeRing = {};
        spectrumWrite = 0;
        reportedDecision = -1;
        clashOnsets.fill(-1);
        capturing = false;
        latencyFadePos = 0;
    }
    for (std::size_t i = 0; i < controls.size(); ++i)
        smoothed[i].setTargetValue(parameters[i]->load(std::memory_order_relaxed));
    for (auto p : {Align, Latency, Rotation, OptimizeSync, RetriggerSync, Duck, Mono, Guard, Listen, Bypass, DuckAuto})
        controls[p] = smoothed[p].getTargetValue();

    bypass.setBypassed(forcedBypass || controls[Bypass] > 0.5f);
    manualDelay.setTargetValue(rate * neutralAtZero(manual.delayMs) / 1000);
    polarityFade.setBypassed(manual.polarity);
    allpassFade.setBypassed(manual.allpass);
    if (!manualFiltersSeeded)
    {
        smoothAllpassFreq.setCurrentAndTargetValue(manual.frequency);
        smoothRotatorQ.setCurrentAndTargetValue(manual.q);
        smoothCrossoverFreq.setCurrentAndTargetValue(manual.crossoverHz);
        manualFiltersSeeded = true;
    }
    else
    {
        smoothAllpassFreq.setTargetValue(manual.frequency);
        smoothRotatorQ.setTargetValue(manual.q);
        smoothCrossoverFreq.setTargetValue(manual.crossoverHz);
    }
    controlCountdown = 0;
}

void ProcessorChain::updateControls() noexcept
{
    auto& engine = engines[mode];
    PhaseAlignmentEngine::Settings settings;
    settings.align = static_cast<PhaseAlignmentEngine::AlignMode>(choiceIndex(controls[Align], 2));
    settings.rotation = static_cast<PhaseAlignmentEngine::RotationMode>(choiceIndex(controls[Rotation], 2));
    settings.thresholdDb = controls[Threshold];
    settings.optimizeAtMs = controls[Optimize];
    settings.optimizeUnit = static_cast<MusicalTime::Unit>(choiceIndex(controls[OptimizeSync], 9));
    settings.retriggerMs = controls[Retrigger];
    settings.retriggerUnit = static_cast<MusicalTime::Unit>(choiceIndex(controls[RetriggerSync], 9));
    settings.manualPhaseOffsetDeg = neutralAtZero(controls[Phase]);
    settings.bpm = tempo;
    settings.taperReferenceScale = controls[Taper] / 120;
    engine.setSettings(settings);
    if (autoAlign.exchange(false, std::memory_order_acq_rel))
        engine.triggerAutoAlignOnce();
    const int duckMode = choiceIndex(controls[Duck], 2);
    const int effectiveDuckMode = duckMode == 0 && controls[DuckAuto] > 0.5f ? 2 : duckMode;
    ducker.setParameters(static_cast<KickShapedDucker::DuckMode>(effectiveDuckMode), controls[Amount] / 100,
                         controls[DuckFrequency], controls[Release]);
    mono.setParameters(controls[Mono] > 0.5f, controls[MonoFrequency]);

    const float apFreq = smoothAllpassFreq.getCurrentValue();
    const float apQ = std::max(0.05f, smoothRotatorQ.getCurrentValue());
    if (std::abs(apFreq - lastAllpassFreq) > 1.0e-4f || std::abs(apQ - lastRotatorQ) > 1.0e-5f)
    {
        lastAllpassFreq = apFreq;
        lastRotatorQ = apQ;
        const double w = 2 * detail::pi * std::min(double(apFreq), rate * 0.45) / rate;
        const double alpha = std::sin(w) / (2 * apQ);
        const double scale = 1 / (1 + alpha);
        const double a1 = -2 * std::cos(w) * scale;
        const double a2 = (1 - alpha) * scale;
        coefficients = {a2, a1, 1, a1, a2};
    }
    const float xoverHz = smoothCrossoverFreq.getCurrentValue();
    if (overrides.crossover && std::abs(configuredManualCrossover - xoverHz) > 1.0e-4f)
    {
        configuredManualCrossover = xoverHz;
        for (auto* crossover : {&manualLow, &nominalLow})
            crossover->setCutoffFrequency(std::min(double(configuredManualCrossover), rate * 0.45));
    }
}

ProcessorChain::Frame ProcessorChain::process(const float* bass, float kickLeft, float kickRight, bool sidechain) noexcept
{
    for (auto p : {Threshold, Optimize, Retrigger, Phase, Taper, Amount, DuckFrequency, Release, MonoFrequency})
        controls[p] = smoothed[p].getNextValue();
    smoothAllpassFreq.getNextValue();
    smoothRotatorQ.getNextValue();
    smoothCrossoverFreq.getNextValue();
    if (--controlCountdown <= 0)
    {
        updateControls();
        controlCountdown = 32;
    }

    auto& engine = engines[mode];
    const double delaySamples = manualDelay.getNextValue();
    engine.setBassAdvance(std::max(0.0, -delaySamples));
    Frame result;
    const float* in[] {&bass[0], &bass[1]};
    float* out[] {&result.bass[0], &result.bass[1]};
    float kickPeak = 0;
    engine.process(in, &kickLeft, &kickRight, out, &result.kick, 1, &kickPeak);

    if (sidechain && std::max(std::abs(kickLeft), std::abs(kickRight)) > 0.0001f)
        hold = static_cast<int>(rate * 0.25);
    else if (hold > 0)
        --hold;
    busConnected = sidechain;
    result.present = sidechain && hold > 0;

    const int delay = latency();
    const int capacity = static_cast<int>(dryLines[0].size());
    const int read = (write + capacity - delay) % capacity;
    const int manualCapacity = static_cast<int>(manualLines[0].size());
    const auto readTap = [&](const auto& line, double samples)
    {
        const auto whole = static_cast<int>(samples);
        const auto tap = (manualWrite + manualCapacity - whole) % manualCapacity;
        const auto fraction = samples - whole;
        const double x = line[tap];
        return fraction == 0 ? x : std::lerp(x, double(line[(tap + manualCapacity - 1) % manualCapacity]), fraction);
    };
    const double advance = engine.getBassAdvance();
    const double extraDelay = std::max(0.0, delaySamples);
    const double polarity = 1 - 2 * polarityFade.nextMix();
    const double allpass = allpassFade.nextMix();
    const float latencyGain = latencyFadePos < latencyFadeLen
        ? static_cast<float>(detail::raisedCosine(static_cast<double>(++latencyFadePos) / latencyFadeLen))
        : 1.0f;
    std::array<float, 2> dry {};
    for (int ch = 0; ch < channels; ++ch)
    {
        dryLines[ch][write] = bass[ch];
        dry[ch] = dryLines[ch][read];
        const double x = result.bass[ch];
        advanceLines[ch][manualWrite] = static_cast<float>(x);
        double low = x, high = 0;
        if (overrides.crossover)
        {
            double unused = 0;
            manualLow.processSample(ch, x, low, unused);
            nominalLow.processSample(ch, readTap(advanceLines[ch], advance), unused, high);
        }
        manualLines[ch][manualWrite] = static_cast<float>(low);
        const double wet = polarity * readTap(manualLines[ch], extraDelay);
        // Keep the all-pass state warm even while its dry gain is one.
        double filtered = wet;
        for (int stage = 0; stage < overrides.stages; ++stage)
            filtered = rotation[ch][stage].tick(filtered, coefficients);
        if (overrides.crossover || extraDelay != 0 || polarity != 1 || allpass != 0)
            result.bass[ch] = static_cast<float>(high + std::lerp(wet, filtered, allpass));
        if (latencyGain < 1.0f)
            result.bass[ch] *= latencyGain;
    }
    write = (write + 1) % capacity;
    manualWrite = (manualWrite + 1) % manualCapacity;

    ducker.process(result.bass.data(), channels, kickPeak);
    mono.process(result.bass.data(), channels);
    peak.process(result.bass.data(), dry.data(), channels, result.kick, controls[Guard] > 0.5f);
    const float dryMix = bypass.nextMix();
    for (int ch = 0; ch < channels; ++ch)
    {
        result.dry += dry[ch] / static_cast<float>(channels);
        result.processed += result.bass[ch] / static_cast<float>(channels);
        switch (choiceIndex(controls[Listen], 3))
        {
            case 1: result.bass[ch] += result.kick; break;
            case 2: result.bass[ch] = result.kick; break;
            case 3: result.bass[ch] -= dry[ch]; break;
            default: break;
        }
        result.bass[ch] = ClicklessBypass::process(result.bass[ch], dry[ch], dryMix);
    }
    result.processed = ClicklessBypass::process(result.processed, result.dry, dryMix);
    if (captureSpectrum)
    {
        const auto slot = static_cast<std::size_t>(spectrumWrite++);
        spectrumCapture.kick[slot] = result.kick;
        spectrumCapture.bassPre[slot] = result.dry;
        spectrumCapture.bassPost[slot] = result.processed;
        if (spectrumWrite == kSpectrumSamples)
        {
            spectrum.publish(spectrumCapture);
            spectrumWrite = 0;
        }
    }
    storeScope({result.kick, result.dry, result.processed, ducker.getDuckGain()}, result.present);
    return result;
}

void ProcessorChain::storeScope(ScopeSample frame, bool present) noexcept
{
    static constexpr int kPublishTicks = kScopeSamples / 7; // ~16.4 ms (~61 Hz)
    const auto& telemetry = engines[mode].getTelemetry();
    const bool detected = telemetry.detectedHits != seenHits;
    if (detected)
    {
        seenHits = telemetry.detectedHits;
        detectedHold = static_cast<int>(rate * 0.25);
        ++triggerSeq;
        const auto slot = hitSequence % capture.clashMap.size();
        clashOnsets[slot] = telemetry.lastOnset;
        capture.clashMap[slot] = {0, 0, -120, false, ++hitSequence};
    }
    if (detectedHold > 0)
        --detectedHold;
    if (telemetry.lastDecision != reportedDecision)
    {
        reportedDecision = telemetry.lastDecision;
        for (std::size_t slot = 0; slot < clashOnsets.size(); ++slot)
            if (clashOnsets[slot] >= 0 && clashOnsets[slot] == telemetry.lastDecidedOnset)
            {
                auto& hit = capture.clashMap[slot];
                hit.coherence = static_cast<float>(std::clamp(telemetry.lastAcceptedCoherence, 0.0, 1.0));
                hit.thetaDeg = static_cast<float>(telemetry.lastAcceptedAngle * 180 / detail::pi);
                hit.valid = true;
            }
    }
    if (hitSequence != 0)
    {
        auto& newest = capture.clashMap[(hitSequence - 1) % capture.clashMap.size()];
        newest.sumPeakDb = std::max(newest.sumPeakDb, peak.sumPeakDb());
    }
    if (triggers.tick(detected, latency()))
    {
        if (capturing && captureWrite > kScopePreTriggerSamples)
        {
            // A fast roll can interrupt every window before 115 ms.
            capture.validSamples = captureWrite;
            capture.interrupted = true;
            publishScope(present, true);
            capture.interrupted = false;
        }
        capturing = true;
        constexpr int pre = kScopePreTriggerSamples;
        captureWrite = 0;
        for (int n = 0; n < pre; ++n)
        {
            const auto& earlier = scopeRing[(scopeWrite + kScopeSamples - pre + n) % kScopeSamples];
            capture.kick[n] = earlier.kick;
            capture.bassPre[n] = earlier.dry;
            capture.bassPost[n] = earlier.wet;
            capture.duckGain[n] = earlier.gain;
            capture.sum[n] = earlier.wet + earlier.kick;
            ++captureWrite;
        }
        // Surface the newly aligned transient quickly (~8 ms) instead of waiting a full window.
        publishCountdown = std::max(1, kPublishTicks / 2);
    }
    scopeClock += kScopeSamples;
    const double interval = rate * 0.115;
    if (scopeClock < interval)
        return;
    scopeClock -= interval;
    scopeRing[scopeWrite] = frame;
    scopeWrite = (scopeWrite + 1) % kScopeSamples;
    ++scopeTicks;
    ++ticksSincePublish;
    if (publishCountdown > 0)
        --publishCountdown;

    if (capturing)
    {
        const int n = captureWrite++;
        capture.kick[n] = frame.kick;
        capture.bassPre[n] = frame.dry;
        capture.bassPost[n] = frame.wet;
        capture.duckGain[n] = frame.gain;
        capture.sum[n] = frame.wet + frame.kick;
        if (captureWrite == kScopeSamples)
        {
            capturing = false;
            capture.validSamples = kScopeSamples;
            publishScope(present, true);
            publishCountdown = kPublishTicks;
        }
        else if (publishCountdown == 0)
        {
            capture.validSamples = captureWrite;
            publishScope(present, true);
            publishCountdown = kPublishTicks;
        }
    }
    else if (publishCountdown == 0)
    {
        for (int n = 0; n < kScopeSamples; ++n)
        {
            const auto& sample = scopeRing[(scopeWrite + n) % kScopeSamples];
            capture.kick[n] = sample.kick;
            capture.bassPre[n] = sample.dry;
            capture.bassPost[n] = sample.wet;
            capture.duckGain[n] = sample.gain;
            capture.sum[n] = sample.wet + sample.kick;
        }
        capture.validSamples = kScopeSamples;
        publishScope(present, false);
        publishCountdown = kPublishTicks;
    }
}

void ProcessorChain::publishScope(bool present, bool triggerLocked) noexcept
{
    const auto& telemetry = engines[mode].getTelemetry();
    capture.thetaDeg = static_cast<float>(telemetry.angleRadians * 180 / detail::pi);
    capture.coherence = static_cast<float>(std::clamp(telemetry.coherence, 0.0, 1.0));
    capture.sumPeakDb = peak.sumPeakDb();
    capture.peakDeltaDb = peak.peakDeltaDb();
    capture.optimizeAtMs = static_cast<float>(MusicalTime::milliseconds(
        static_cast<MusicalTime::Unit>(choiceIndex(controls[OptimizeSync], 9)), controls[Optimize], tempo));
    capture.windowMs = 115;
    capture.triggerLocked = triggerLocked;
    capture.sidechainPresent = present;
    capture.sidechainDetected = detectedHold > 0 && present;
    capture.alignmentValid = capture.sidechainDetected && telemetry.alignmentValid;
    capture.alignmentRejected = capture.sidechainDetected && telemetry.alignmentRejected;
    capture.wideKick = capture.sidechainDetected && telemetry.wideKick;
    capture.bypassed = forcedBypass || controls[Bypass] > 0.5f;
    capture.overZeroDb = peak.overZeroDb();
    capture.autoAlignOnceActive = telemetry.autoAlign == PhaseAlignmentEngine::AutoAlignStatus::Collecting;
    capture.latencySamples = latency();
    capture.alignMode = choiceIndex(controls[Align], 2);
    capture.latencyMode = mode;
    capture.rotationMode = choiceIndex(controls[Rotation], 2);
    capture.triggerSeq = triggerSeq;
    capture.frameSeq = ++sequence;
    readout.update(capture, double(ticksSincePublish) * 0.115 / kScopeSamples, tempo, busConnected);
    if (triggerLocked && (capture.validSamples == kScopeSamples || capture.interrupted))
        completed.publish(capture);
    scope.publish(capture);
    peak.decayWindow(static_cast<double>(ticksSincePublish) * 0.115 / kScopeSamples);
    ticksSincePublish = 0;
    scopeTicks = 0;
}
}
