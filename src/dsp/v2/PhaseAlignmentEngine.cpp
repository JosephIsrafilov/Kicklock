#include "PhaseAlignmentEngine.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
double wrap(double radians) noexcept { return std::remainder(radians, 2 * detail::pi); }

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
    estimator.prepare(rate);
    const auto transformSize = static_cast<std::size_t>(estimator.getTransformSize());
    for (auto& line : bassDelay)
        line.resize(static_cast<std::size_t>(latency + 1));
    kickDelay.resize(static_cast<std::size_t>(latency + 1));
    kickLowDelay.resize(kickDelay.size());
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
    eventCount = 0;
    telemetry = {};
    followSums = autoSums = {};
    for (auto& line : bassDelay)
        std::fill(line.begin(), line.end(), 0);
    for (auto* line : {&kickDelay, &kickLowDelay, &bassHistory, &kickHistory})
        std::fill(line->begin(), line->end(), 0);
    for (auto* filter : {&kickLow, &bassLow, &iLow, &qLow})
        filter->prepare(rate);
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
    taperMix.reset(settings.rotation == RotationMode::SubTaper);
    bassAdvance = renderedAdvance = 0;
    setSettings(settings);
}

void PhaseAlignmentEngine::setSettings(Settings next) noexcept
{
    if (next.align != settings.align)
    {
        eventCount = 0;
        learnedAngle = 0;
        inverted = false;
        telemetry.autoAlign = AutoAlignStatus::Idle;
        telemetry.autoAlignHits = 0;
        followSums = {};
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

void PhaseAlignmentEngine::collect(double kick, double bassI, double bassQ) noexcept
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
            }
        }
        if (clock != event.end)
        {
            ++index;
            continue;
        }

        auto sums = event.sums;
        Estimate estimate;
        if (usesIir())
            estimate = estimator.evaluate(sums, inverted);
        else
        {
            const auto size = kickHistory.size();
            const auto next = static_cast<std::size_t>(clock + 1) % size;
            for (std::size_t i = 0; i < size; ++i)
            {
                orderedKick[i] = kickHistory[(next + i) % size];
                orderedBass[i] = bassHistory[(next + i) % size];
            }
            estimate = estimator.lookahead(orderedKick, orderedBass, static_cast<int>(size) - event.width,
                                           event.width, event.hannOffset, event.hannWidth, inverted, sums);
            if (estimate.valid && settings.align == AlignMode::PerHit && settings.rotation == RotationMode::Light)
                protectLightPolarity(event, estimate);
        }
        const auto onset = event.onset;
        std::move(pending.begin() + index + 1, pending.begin() + eventCount, pending.begin() + index);
        --eventCount;
        if (estimate.valid)
        {
            telemetry.lastDecidedOnset = onset;
            accept(estimate, sums);
        }
    }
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
    }
    else
        learnedAngle = estimate.radians;

    inverted = estimate.inverted;
    if (settings.rotation == RotationMode::Light)
        learnedAngle = inverted ? detail::pi : 0;
    applyAngle();
}

void PhaseAlignmentEngine::follow(double kick, double bassI, double bassQ) noexcept
{
    followSums.follow(kick, bassI, bassQ, followAlpha);
    if (clock - lastFollow < retrigger)
        return;
    const auto result = estimator.evaluate(followSums, inverted);
    if (!result.valid || result.coherence < 0.25)
        return;

    const double next = settings.rotation == RotationMode::Light
        ? (result.inverted ? detail::pi : 0) : result.radians;
    if (std::abs(wrap(next - learnedAngle)) <= 12 * detail::pi / 180)
        return;
    const double uncorrelated = followSums.kickEnergy + followSums.bassEnergy;
    const auto energy = [&](double theta)
    {
        return uncorrelated + 2 * (followSums.c * std::cos(theta) + followSums.s * std::sin(theta));
    };
    if (energy(next) <= std::pow(10.0, 0.05) * std::max(energy(learnedAngle), 1e-12))
        return;
    lastFollow = clock;
    telemetry.lastDecision = clock;
    telemetry.coherence = result.coherence;
    learnedAngle = next;
    inverted = result.inverted;
    applyAngle();
}

void PhaseAlignmentEngine::process(const float* const* bass, const float* kickLeft, const float* kickRight,
                                  float* const* output, float* alignedKick, int frames) noexcept
{
    const juce::ScopedNoDenormals noDenormals;
    for (int frame = 0; frame < frames; ++frame)
    {
        const double left = kickLeft != nullptr ? kickLeft[frame] : 0;
        const double right = kickRight != nullptr ? kickRight[frame] : left;
        processFrame(bass, left, right, output, alignedKick, frame);
    }
}

void PhaseAlignmentEngine::processFrame(const float* const* bass, double left, double right,
                                       float* const* output, float* alignedKick, int frame) noexcept
{
    const auto delaySize = kickDelay.size();
    const auto write = static_cast<std::size_t>(clock) % delaySize;
    const auto delayed = [&](int count) { return (write + delaySize - count) % delaySize; };
    const bool studio = mode == LatencyMode::Studio;
    const bool subTaper = settings.rotation == RotationMode::SubTaper;
    const float taper = studio ? taperMix.nextMix() : (subTaper ? 1.0f : 0.0f);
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
    kickDelay[write] = kick;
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
    bassHistory[history] = bassLow.process(mono / channels);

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
    collect(filteredKick, filteredI, filteredQ);
    if (settings.align == AlignMode::Follow)
        follow(kickLowDelay[delayed(latency)], filteredI, filteredQ);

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
    for (int ch = 0; ch < channels; ++ch)
        output[ch][frame] = std::lerp(rotated[ch], wet[ch], taper);
    if (alignedKick != nullptr)
        alignedKick[frame] = static_cast<float>(kickDelay[delayed(latency)]);
    ++clock;
}
}
