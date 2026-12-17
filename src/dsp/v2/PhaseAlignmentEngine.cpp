#include "PhaseAlignmentEngine.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
double wrap(double radians) noexcept { return std::remainder(radians, 2 * detail::pi); }

// A Side-dominant low end cannot provide one defensible phase target.
bool noStableMid(double midEnergy, double sideEnergy) noexcept
{
    return sideEnergy > 1e-9 && midEnergy < 0.125 * sideEnergy;
}

double finiteOr(double value, double fallback) noexcept
{
    return std::isfinite(value) ? value : fallback;
}
}

int PhaseAlignmentEngine::samples(double ms) const noexcept
{
    return static_cast<int>(std::lround(rate * ms / 1000));
}

void PhaseAlignmentEngine::prepare(double sampleRate, int count, LatencyMode latencyMode, double taperHz)
{
    rate = finiteOr(sampleRate, 48000);
    if (rate <= 80)
        rate = 48000;
    channels = std::clamp(count, 1, 2);
    mode = latencyMode;
    if (!usesIir())
        hilbertFir.prepare(rate, channels);
    else
        hilbertIir.prepare(rate, channels);
    if (mode == LatencyMode::Studio)
        studioTaper.prepare(rate, channels, 0, taperHz, std::clamp(taperHz * 2.5, taperHz + 60, 600.0), samples(96));
    else
        liveTaper.prepare(rate, channels, 0, 60, usesIir() ? liveFadeMs : 12);

    latency = mode == LatencyMode::Studio ? samples(96)
              : mode == LatencyMode::Short ? hilbertFir.getLatencySamples() : 0;
    hilbertInputDelay = usesIir() ? 0 : latency - hilbertFir.getLatencySamples();
    taperInputDelay = mode == LatencyMode::Studio ? latency - studioTaper.getLatencySamples() : latency;

    detector.prepare(rate);
    crossfader.prepare(rate, channels, usesIir() ? liveFadeMs : 12);
    taperMix.prepare(rate);
    liveIirMix.prepare(rate, liveFadeMs);
    livePolarity.prepare(rate, channels, liveFadeMs);
    perHitHold = samples(180);
    prerollFade = samples(12);
    attackHold = samples(15);
    // The Studio window can resolve the fundamental without relying on
    // upper harmonics. Keep the window centered on the requested time so
    // later cycles do not displace the attack on detuned bass.
    estimator.prepare(rate);
    const auto transformSize = static_cast<std::size_t>(estimator.getTransformSize());
    for (auto& line : bassDelay)
        line.resize(static_cast<std::size_t>(latency + 1));
    kickDelay.resize(static_cast<std::size_t>(latency + 1));
    kickPeakDelay.resize(kickDelay.size());
    kickLowDelay.resize(kickDelay.size());
    sideLowDelay.resize(kickDelay.size());
    bassHistory.resize(transformSize);
    kickHistory.resize(transformSize);
    orderedBass.resize(transformSize);
    orderedKick.resize(transformSize);
    followAlpha = -std::expm1(-1 / (rate * 0.075));
    reset();
}

void PhaseAlignmentEngine::reset() noexcept
{
    clock = 0;
    lastFollow = -retrigger;
    learnedAngle = 0;
    inverted = false;
    eventCount = renderCount = 0;
    correctionExpires = lastRenderedOnset = -1;
    protectedHit.start = -1;
    learnedValid = false;
    followSideEnergy = followRawCross = followRawBassEnergy = 0;
    telemetry = {};
    followSums = autoSums = {};
    for (auto& line : bassDelay)
        std::fill(line.begin(), line.end(), 0);
    for (auto* line : {&kickDelay, &kickPeakDelay, &kickLowDelay, &sideLowDelay, &bassHistory, &kickHistory})
        std::fill(line->begin(), line->end(), 0);
    for (auto* filter : {&kickLow, &sideLow, &bassLow, &iLow, &qLow})
        filter->prepare(rate, mode == LatencyMode::Studio ? 120.0 : 200.0);
    detector.reset();
    if (usesIir())
        hilbertIir.reset();
    else
        hilbertFir.reset();
    if (mode == LatencyMode::Studio)
    {
        studioTaper.setPhase(0);
        studioTaper.reset();
    }
    else
    {
        liveTaper.setPhase(0);
        liveTaper.reset();
    }
    appliedAngle = appliedHz = 0;
    crossfader.reset();
    livePolarity.reset();
    liveIirMix.reset(true);
    taperMix.reset(settings.rotation == RotationMode::SubTaper);
    bassAdvance = renderedAdvance = 0;
    setSettings(settings);
}

void PhaseAlignmentEngine::setSettings(Settings next) noexcept
{
    if (next.align != settings.align)
    {
        eventCount = renderCount = 0;
        correctionExpires = lastRenderedOnset = -1;
        protectedHit.start = -1;
        learnedValid = false;
        learnedAngle = 0;
        telemetry.alignmentValid = telemetry.alignmentRejected = telemetry.wideKick = false;
        telemetry.coherence = 0;
        inverted = false;
        telemetry.autoAlign = AutoAlignStatus::Idle;
        telemetry.autoAlignHits = 0;
        followSums = {};
        followSideEnergy = followRawCross = followRawBassEnergy = 0;
        lastFollow = clock - retrigger;
    }
    settings = next;
    taperMix.setBypassed(settings.rotation == RotationMode::SubTaper);
    const double retriggerMs = MusicalTime::milliseconds(settings.retriggerUnit, settings.retriggerMs, settings.bpm);
    const double holdMs = std::clamp(finiteOr(retriggerMs, 100), 20.0, 1000.0);
    retrigger = samples(holdMs);
    optimizeMs = std::clamp(finiteOr(MusicalTime::milliseconds(settings.optimizeUnit, settings.optimizeAtMs, settings.bpm), 36), 0.0, 80.0);
    detector.setParameters(finiteOr(settings.thresholdDb, -30), holdMs);
    applyAngle();
}

void PhaseAlignmentEngine::triggerAutoAlignOnce() noexcept
{
    if (settings.align != AlignMode::Static)
        return;
    eventCount = 0;
    autoSums = {};
    telemetry.autoAlignHits = 0;
    telemetry.autoAlign = AutoAlignStatus::Collecting;
}

double PhaseAlignmentEngine::manualRadians() const noexcept
{
    return std::clamp(finiteOr(settings.manualPhaseOffsetDeg, 0), -180.0, 180.0) * detail::pi / 180;
}

void PhaseAlignmentEngine::applyAngle() noexcept
{
    double angle = wrap(learnedAngle + manualRadians());
    if (settings.rotation == RotationMode::Light)
        angle = std::cos(angle) < 0 ? detail::pi : 0;
    telemetry.angleRadians = angle;
    if (usesIir())
    {
        // Light is a literal polarity operation. Full's IIR analytic path is
        // allowed to color phase only while a full rotation is actually in use.
        livePolarity.setPhase(settings.rotation == RotationMode::Light ? angle : 0,
                              DualBranchCrossfader::Mode::light);
        liveIirMix.setBypassed(settings.rotation != RotationMode::Full ||
                              (!learnedValid && manualRadians() == 0));
    }
    const double referenceHz = telemetry.dominantHz * settings.taperReferenceScale;
    if (angle == appliedAngle && appliedRotation == settings.rotation && appliedHz == referenceHz)
        return;
    appliedAngle = angle;
    appliedRotation = settings.rotation;
    appliedHz = referenceHz;
    if (settings.rotation == RotationMode::SubTaper)
    {
        if (mode == LatencyMode::Studio)
            studioTaper.setPhase(angle);
        else
            liveTaper.setPhase(angle, referenceHz);
    }
    else
        crossfader.setPhase(angle, settings.rotation == RotationMode::Light
                                     ? DualBranchCrossfader::Mode::light : DualBranchCrossfader::Mode::full);
}

void PhaseAlignmentEngine::detect(double left, double right) noexcept
{
    if (!detector.processSample(left, right))
        return;
    ++telemetry.detectedHits;
    telemetry.lastOnset = clock;
    if (settings.align == AlignMode::PerHit)
    {
        telemetry.alignmentValid = telemetry.alignmentRejected = telemetry.wideKick = false;
        if (usesIir())
        {
            // No lookahead: never use the last kick's angle as the next kick's attack.
            learnedAngle = 0;
            learnedValid = inverted = false;
            correctionExpires = -1;
            applyAngle();
        }
    }
    if (settings.align == AlignMode::Follow
        || (settings.align == AlignMode::Static && telemetry.autoAlign != AutoAlignStatus::Collecting)
        || eventCount == static_cast<int>(pending.size()))
        return;

    const bool live = usesIir();
    const bool liveBody = live && settings.align == AlignMode::PerHit;
    const double widthMs = live ? 20
                                : mode == LatencyMode::Studio ? 64 : 32;
    if (liveBody)
    {
        const int first = samples(liveBodyStartMs);
        const int end = samples(std::clamp(optimizeMs, 14.0, 30.0));
        const int width = std::max(2, end - first);
        pending[eventCount++] = {clock, clock + end - 1, width, 0, width, {}};
        return;
    }
    const int hannWidth = std::max(2, samples(widthMs));
    const int limit = live ? hannWidth : samples(mode == LatencyMode::Studio ? 80 : 32);
    const int center = samples(std::min(optimizeMs, mode == LatencyMode::Short ? 32.0 : 80.0));
    const int nominalStart = live ? 0 : center - hannWidth / 2;
    const int first = std::max(0, nominalStart);
    const int end = std::min(limit, nominalStart + hannWidth);
    pending[eventCount++] = {clock, clock + end - 1, end - first, first - nominalStart, hannWidth, {}};
}

void PhaseAlignmentEngine::collect(double kick, double side, double inputMid, double rawBass, double bassI, double bassQ) noexcept
{
    for (int index = 0; index < eventCount;)
    {
        auto& event = pending[index];
        if (usesIir())
        {
            const auto first = event.end + 1 - event.width;
            if (clock >= first)
            {
                const double offset = static_cast<double>(clock - first);
                // Fade in the correlation weight after the skipped click,
                // then retain the late body samples at full weight.
                const double w = detail::raisedCosine(
                    std::min(1.0, offset / std::max(1, samples(liveBodyRampMs))));
                event.sums.add(kick, bassI, bassQ, w);
                event.midEnergy += w * kick * kick;
                event.sideEnergy += w * side * side;
                event.rawCross += w * kick * rawBass;
                event.rawBassEnergy += w * rawBass * rawBass;
                event.inputEnergy += w * inputMid * inputMid;
            }
        }
        else if (clock >= event.end + 1 - event.width)
        {
            const auto n = static_cast<double>(clock - (event.end + 1 - event.width));
            const double w = detail::raisedCosine(2 * (n + event.hannOffset) / (event.hannWidth - 1));
            event.midEnergy += w * kick * kick;
            event.sideEnergy += w * side * side;
        }
        if (clock != event.end)
        {
            ++index;
            continue;
        }

        auto sums = event.sums;
        Estimate estimate;
        if (usesIir())
        {
            estimate = estimator.evaluate(sums, inverted);
            // Live I/Q and the low-pass may ring after the input stops.
            // Require actual bass in the same window at the estimator's -55 dB floor.
            estimate.valid = estimate.valid && event.inputEnergy >= sums.weight * 3.162277660168379e-6;
            if (settings.rotation == RotationMode::Light && estimate.valid)
            {
                const auto corr = event.rawCross / std::sqrt(sums.kickEnergy * event.rawBassEnergy + 1e-12);
                estimate.inverted = corr < -0.05 || (inverted && corr <= 0.05);
            }
        }
        else
        {
            const auto size = kickHistory.size();
            const auto next = static_cast<std::size_t>(clock + 1) % size;
            for (std::size_t i = 0; i < size; ++i)
            {
                orderedKick[i] = kickHistory[(next + i) % size];
                orderedBass[i] = bassHistory[(next + i) % size];
            }
            const bool mayProtect = mode == LatencyMode::Studio && settings.align == AlignMode::PerHit
                && settings.rotation == RotationMode::Full && manualRadians() == 0;
            const int relativeOnset = static_cast<int>(size) - static_cast<int>(event.end + 1 - event.onset);
            estimate = estimator.lookahead(orderedKick, orderedBass, static_cast<int>(size) - event.width,
                                           event.width, event.hannOffset, event.hannWidth, inverted, sums,
                                           mayProtect ? relativeOnset : -1, attackHold);
            if (estimate.valid && settings.align == AlignMode::PerHit && settings.rotation == RotationMode::Light)
                protectLightPolarity(event, estimate);
        }
        const auto onset = event.onset;
        const bool wide = noStableMid(event.midEnergy, event.sideEnergy);
        estimate.valid = estimate.valid && !wide;
        std::move(pending.begin() + index + 1, pending.begin() + eventCount, pending.begin() + index);
        --eventCount;
        if (onset == telemetry.lastOnset)
        {
            telemetry.alignmentValid = estimate.valid &&
                (settings.align != AlignMode::Static || telemetry.autoAlignHits == 3);
            telemetry.alignmentRejected = !estimate.valid;
            telemetry.wideKick = wide;
            telemetry.coherence = estimate.valid ? estimate.coherence : 0;
        }
        if (settings.align == AlignMode::PerHit)
        {
            if (estimate.valid)
            {
                telemetry.lastDecidedOnset = onset;
                telemetry.lastDecision = clock;
                telemetry.lastAcceptedCoherence = estimate.coherence;
                double angle = wrap(estimate.radians + manualRadians());
                if (settings.rotation == RotationMode::Light)
                    angle = std::cos((estimate.inverted ? detail::pi : 0) + manualRadians()) < 0 ? detail::pi : 0;
                telemetry.lastAcceptedAngle = angle;
                ++telemetry.validHits;
            }
            schedulePerHit(onset, estimate);
        }
        else if (estimate.valid)
        {
            telemetry.lastDecidedOnset = onset;
            accept(estimate, sums);
        }
    }
}

void PhaseAlignmentEngine::schedulePerHit(std::int64_t onset, const Estimate& estimate) noexcept
{
    // Lookahead's estimate belongs to its own delayed hit, not whatever bass
    // was audible when the analysis finished. Leave room for the existing fade.
    if (renderCount < static_cast<int>(upcoming.size()))
        upcoming[renderCount++] = {onset, std::max(clock, onset + latency - prerollFade), estimate};
}

void PhaseAlignmentEngine::renderPerHit() noexcept
{
    int newest = -1;
    for (int i = 0; i < renderCount; ++i)
        if (upcoming[i].start <= clock && upcoming[i].onset > lastRenderedOnset
            && (newest < 0 || upcoming[i].onset > upcoming[newest].onset))
            newest = i;

    if (newest >= 0)
    {
        const auto& hit = upcoming[newest];
        lastRenderedOnset = hit.onset;
        protectedHit.start = -1;
        if (hit.estimate.valid && hit.estimate.protectAttack)
        {
            protectedHit = {hit.onset, hit.onset + latency + attackHold, hit.estimate};
            applyPerHitEstimate(hit.onset, {});
        }
        else
            applyPerHitEstimate(hit.onset, hit.estimate);
    }
    for (int i = 0; i < renderCount;)
    {
        if (upcoming[i].onset <= lastRenderedOnset || upcoming[i].start <= clock)
            upcoming[i] = upcoming[--renderCount];
        else
            ++i;
    }

    if (protectedHit.start >= 0 && clock >= protectedHit.start)
    {
        applyPerHitEstimate(protectedHit.onset, protectedHit.estimate);
        protectedHit.start = -1;
    }

    if (correctionExpires >= 0 && clock >= correctionExpires)
    {
        correctionExpires = -1;
        learnedAngle = 0;
        learnedValid = inverted = false;
        telemetry.alignmentValid = false;
        applyAngle();
    }
}

void PhaseAlignmentEngine::applyPerHitEstimate(std::int64_t onset, const Estimate& estimate) noexcept
{
    learnedValid = estimate.valid;
    learnedAngle = !learnedValid ? 0 : settings.rotation == RotationMode::Light
        ? (estimate.inverted ? detail::pi : 0) : estimate.radians;
    inverted = learnedValid && estimate.inverted;
    if (learnedValid)
        telemetry.dominantHz = estimate.dominantHz;
    correctionExpires = learnedValid ? onset + latency + perHitHold : -1;
    applyAngle();
}

void PhaseAlignmentEngine::protectLightPolarity(const Event& event, Estimate& estimate) const noexcept
{
    // For pure polarity the two choices have identical bass energy. Confirm
    // the selected sign against the audible, unfiltered target window.
    double cross = 0;
    const auto first = event.end + 1 - event.width;
    for (int i = 0; i < event.width; ++i)
    {
        const auto frame = static_cast<std::size_t>(first + i) % kickDelay.size();
        double bass = 0;
        for (int channel = 0; channel < channels; ++channel)
            bass += bassDelay[channel][frame];
        const auto weight = detail::raisedCosine(2.0 * (i + event.hannOffset) / (event.hannWidth - 1));
        cross += weight * kickDelay[frame] * bass;
    }
    if (cross != 0)
        estimate.inverted = cross < 0;
}

void PhaseAlignmentEngine::accept(const Estimate& estimate, const Sums& sums) noexcept
{
    telemetry.coherence = estimate.coherence;
    telemetry.dominantHz = estimate.dominantHz;
    telemetry.lastDecision = clock;
    ++telemetry.validHits;
    if (settings.align == AlignMode::Static)
    {
        if (telemetry.autoAlign != AutoAlignStatus::Collecting)
            return;
        autoSums.c += sums.c;
        autoSums.s += sums.s;
        if (++telemetry.autoAlignHits < 4)
            return;
        telemetry.autoAlign = AutoAlignStatus::Complete;
        eventCount = 0;
        telemetry.foundRadians = std::atan2(autoSums.s, autoSums.c);
        learnedAngle = telemetry.foundRadians;
        learnedValid = true;
    }
    else
        learnedAngle = estimate.radians;

    inverted = estimate.inverted;
    if (settings.rotation == RotationMode::Light)
        learnedAngle = inverted ? detail::pi : 0;
    applyAngle();
    telemetry.lastAcceptedAngle = telemetry.angleRadians;
    telemetry.lastAcceptedCoherence = estimate.coherence;
}

void PhaseAlignmentEngine::follow(double kick, double side, double rawBass, double bassI, double bassQ) noexcept
{
    followSums.follow(kick, bassI, bassQ, followAlpha);
    followSideEnergy += followAlpha * (side * side - followSideEnergy);
    followRawCross += followAlpha * (kick * rawBass - followRawCross);
    followRawBassEnergy += followAlpha * (rawBass * rawBass - followRawBassEnergy);
    if (clock - lastFollow < retrigger)
        return;
    const auto result = estimator.evaluate(followSums, inverted);
    const bool wide = noStableMid(followSums.kickEnergy, followSideEnergy);
    telemetry.wideKick = wide;
    telemetry.alignmentValid = !wide && result.valid && result.coherence >= 0.25;
    telemetry.alignmentRejected = !telemetry.alignmentValid;
    telemetry.coherence = telemetry.alignmentValid ? result.coherence : 0;
    if (!telemetry.alignmentValid)
    {
        if (wide && learnedValid)
        {
            learnedValid = inverted = false;
            learnedAngle = 0;
            applyAngle();
        }
        return;
    }

    const auto rawCorr = followRawCross / std::sqrt(followSums.kickEnergy * followRawBassEnergy + 1e-12);
    const auto reverse = usesIir() ? rawCorr < -0.05 || (inverted && rawCorr <= 0.05) : result.inverted;
    const double next = settings.rotation == RotationMode::Light
        ? (reverse ? detail::pi : 0) : result.radians;
    if (std::abs(wrap(next - learnedAngle)) <= 12 * detail::pi / 180)
        return;
    const double uncorrelated = followSums.kickEnergy + followSums.bassEnergy;
    const auto energy = [&](double theta)
    {
        if (usesIir() && settings.rotation == RotationMode::Light)
            return followSums.kickEnergy + followRawBassEnergy + 2 * followRawCross * std::cos(theta);
        return uncorrelated + 2 * (followSums.c * std::cos(theta) + followSums.s * std::sin(theta));
    };
    if (energy(next) <= std::pow(10.0, 0.05) * std::max(energy(learnedAngle), 1e-12))
        return;
    lastFollow = clock;
    telemetry.lastDecision = clock;
    telemetry.coherence = result.coherence;
    learnedAngle = next;
    learnedValid = true;
    inverted = reverse;
    applyAngle();
}

void PhaseAlignmentEngine::process(const float* const* bass, const float* kickLeft, const float* kickRight,
                                  float* const* output, float* alignedKick, int frames, float* alignedKickPeak) noexcept
{
    const juce::ScopedNoDenormals noDenormals;
    for (int frame = 0; frame < frames; ++frame)
    {
        const double left = kickLeft != nullptr ? kickLeft[frame] : 0;
        const double right = kickRight != nullptr ? kickRight[frame] : left;
        processFrame(bass, left, right, output, alignedKick, alignedKickPeak, frame);
    }
}

void PhaseAlignmentEngine::processFrame(const float* const* bass, double left, double right,
                                       float* const* output, float* alignedKick, float* alignedKickPeak, int frame) noexcept
{
    const auto delaySize = kickDelay.size();
    const auto write = static_cast<std::size_t>(clock) % delaySize;
    const auto delayed = [&](int count) { return (write + delaySize - count) % delaySize; };
    const bool studio = mode == LatencyMode::Studio;
    const float taper = taperMix.nextMix();
    const bool rotate = !studio || taper < 1;
    const bool needQuadrature = rotate || settings.align == AlignMode::Follow;
    const double firAdvance = std::min(bassAdvance, double(hilbertInputDelay));
    const double taperAdvance = std::min(bassAdvance, double(taperInputDelay));
    renderedAdvance = std::lerp(firAdvance, taperAdvance, double(taper));
    const auto readBass = [&](int channel, double count)
    {
        const auto whole = static_cast<int>(count);
        const float x = bassDelay[channel][delayed(whole)];
        const auto fraction = static_cast<float>(count - whole);
        return fraction == 0 ? x : std::lerp(x, bassDelay[channel][delayed(whole + 1)], fraction);
    };
    const auto history = static_cast<std::size_t>(clock) % kickHistory.size();
    const auto kick = (left + right) * 0.5;
    const double filteredKick = kickLow.process(kick);
    const double filteredSide = sideLow.process((left - right) * 0.5);
    const double kickPeak = std::max(std::abs(left), std::abs(right));
    kickDelay[write] = kick;
    kickPeakDelay[write] = kickPeak;
    sideLowDelay[write] = filteredSide;
    kickLowDelay[write] = filteredKick;
    kickHistory[history] = filteredKick;
    float hilbertInput[2] {}, taperInput[2] {}, i[2] {}, q[2] {}, wet[2] {};
    double mono = 0;
    for (int ch = 0; ch < channels; ++ch)
    {
        bassDelay[ch][write] = bass[ch][frame];
        mono += bass[ch][frame];
        hilbertInput[ch] = readBass(ch, hilbertInputDelay - firAdvance);
        taperInput[ch] = readBass(ch, taperInputDelay - taperAdvance);
    }
    const auto rawLow = bassLow.process(mono / channels);
    bassHistory[history] = rawLow;

    double iMono = 0, qMono = 0;
    if (usesIir())
    {
        const double x[2] {hilbertInput[0], hilbertInput[1]};
        double di[2] {}, dq[2] {};
        const double* ip[2] {&x[0], &x[1]};
        double* opI[2] {&di[0], &di[1]};
        double* opQ[2] {&dq[0], &dq[1]};
        hilbertIir.process(ip, opI, opQ, 1);
        for (int ch = 0; ch < channels; ++ch)
        {
            i[ch] = static_cast<float>(di[ch]);
            q[ch] = static_cast<float>(dq[ch]);
            iMono += di[ch];
            qMono += dq[ch];
        }
    }
    else
    {
        const float* ip[2] {&hilbertInput[0], &hilbertInput[1]};
        float* opI[2] {&i[0], &i[1]};
        float* opQ[2] {&q[0], &q[1]};
        if (needQuadrature)
        {
            hilbertFir.process(ip, opI, opQ, 1);
            iMono = static_cast<double>(i[0]) + i[1];
            qMono = static_cast<double>(q[0]) + q[1];
        }
        else
            hilbertFir.feedSampleOnly(ip);
    }

    // These three identical low-pass instances consume the current frame.
    // For Live, I/Q already include the actual IIR renderer's phase response.
    const double filteredI = iLow.process(iMono / channels);
    const double filteredQ = qLow.process(qMono / channels);
    detect(left, right);
    collect(filteredKick, filteredSide, mono / channels, rawLow, filteredI, filteredQ);
    if (settings.align == AlignMode::PerHit)
        renderPerHit();
    if (settings.align == AlignMode::Follow)
        follow(kickLowDelay[delayed(latency)], sideLowDelay[delayed(latency)], rawLow, filteredI, filteredQ);

    if (mode == LatencyMode::Studio)
    {
        const float* ip[2] {&taperInput[0], &taperInput[1]};
        float* op[2] {&wet[0], &wet[1]};
        if (taper > 0)
            studioTaper.process(ip, op, 1);
        else
            studioTaper.feedSampleOnly(ip);
    }
    else
    {
        const double x[2] {taperInput[0], taperInput[1]};
        double y[2] {};
        const double* ip[2] {&x[0], &x[1]};
        double* op[2] {&y[0], &y[1]};
        liveTaper.process(ip, op, 1);
        wet[0] = static_cast<float>(y[0]);
        wet[1] = static_cast<float>(y[1]);
    }

    float rotated[2] {};
    const float* ip[2] {&i[0], &i[1]};
    const float* qp[2] {&q[0], &q[1]};
    float* op[2] {&rotated[0], &rotated[1]};
    if (rotate)
        crossfader.process(ip, qp, op, 1);
    if (usesIir())
    {
        float direct[2] {};
        const float* in[2] {&hilbertInput[0], &hilbertInput[1]};
        float* out[2] {&direct[0], &direct[1]};
        livePolarity.process(in, nullptr, out, 1);
        const auto dryMix = liveIirMix.nextMix();
        for (int ch = 0; ch < channels; ++ch)
            rotated[ch] = std::lerp(rotated[ch], direct[ch], dryMix);
    }
    for (int ch = 0; ch < channels; ++ch)
        output[ch][frame] = std::lerp(rotated[ch], wet[ch], taper);
    if (alignedKick != nullptr)
        alignedKick[frame] = static_cast<float>(kickDelay[delayed(latency)]);
    if (alignedKickPeak != nullptr)
        alignedKickPeak[frame] = static_cast<float>(kickPeakDelay[delayed(latency)]);
    ++clock;
}
}
