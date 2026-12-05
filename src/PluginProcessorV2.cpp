#include "PluginProcessor.h"
#include "dsp/v2/ProcessorChain.h"
#include "dsp/v2/DspMath.h"

juce::AudioProcessorParameter* KickLockAudioProcessor::getBypassParameter() const
{
    return apvts.getParameter("v2_bypass");
}

bool KickLockAudioProcessor::undo()
{
    apvts.copyState();
    return parameterUndo.undo();
}

bool KickLockAudioProcessor::redo()
{
    apvts.copyState();
    return parameterUndo.redo();
}

void KickLockAudioProcessor::setUiScale(float scale) noexcept
{
    uiScale.store(std::isfinite(scale) ? std::clamp(scale, 0.8f, 1.75f) : 1.0f);
}

void KickLockAudioProcessor::triggerAutoAlignOnce() noexcept { v2Chain->triggerAutoAlignOnce(); }
int KickLockAudioProcessor::getV2LatencySamples() const noexcept { return v2Chain->latency(); }
void KickLockAudioProcessor::syncV2HostLatency() { v2Chain->syncHostLatency(); }
bool KickLockAudioProcessor::readScopeFrame(kicklock::v2::ScopeFrame& frame) noexcept
{
    return v2Chain->readScope(frame);
}

void KickLockAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processV2Block(buffer, false);
}

void KickLockAudioProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processV2Block(buffer, true);
}

void KickLockAudioProcessor::processV2Block(juce::AudioBuffer<float>& buffer, bool bypassed)
{
    const juce::ScopedNoDenormals noDenormals;
    auto main = getBusBuffer(buffer, false, 0);
    const auto sidechain = getBusBuffer(buffer, true, 1);
    const bool connected = isSidechainBusActive(sidechain);
    const int channels = main.getNumChannels();
    const int frames = main.getNumSamples();
    if (channels == 0 || frames == 0)
        return;

    double bpm = 120;
    bool hasTempo = false;
    if (auto* play = getPlayHead())
        if (const auto position = play->getPosition())
            if (const auto value = position->getBpm(); value && *value > 0 && std::isfinite(*value))
            {
                bpm = *value;
                hasTempo = true;
            }
    tempoAvailable.store(hasTempo, std::memory_order_relaxed);
    latestBpm.store(hasTempo ? float(bpm) : 0, std::memory_order_relaxed);

    serviceLearnAudioCommands();
    drainPendingMapUpdates();
    drainDynamicMapUpdates();
    const float crossover = crossoverFreqParam->load();
    if (crossover != lastPublishedCrossoverHz)
    {
        rawBassLowpass.setCutoffFrequency(crossover);
        rawKickLowpass.setCutoffFrequency(crossover);
        processedBassLowpass.setCutoffFrequency(crossover);
        processedKickLowpass.setCutoffFrequency(crossover);
        analysisBassCrossoverSim.setCutoffFrequency(crossover);
        lastPublishedCrossoverHz = crossover;
    }
    BlockObservationStats observation;
    processObservationCapture(main, sidechain, connected, frames, observation);
    updateActivityAndSignalState(connected, observation, frames);
    const float pitch = pitchTracker.getFrequencyHz();
    trackedBassHz.store(pitch, std::memory_order_relaxed);

    const bool allpass = getEffectivePhaseFilterEnabled();
    const auto allpassHz = allpass && pitchTrackParam->load() > 0.5f && pitch > 0
        ? std::clamp(pitch, 20.0f, 500.0f) : getEffectiveAllpassFreqHz();
    v2Chain->beginBlock(bpm, bypassed, { getEffectiveDelayMs(), allpassHz,
        rotatorQParam->load(), crossover, 2 + kicklock::v2::detail::choiceIndex(rotatorStagesParam->load(), 2),
        getEffectivePolarityInvert(), allpass, crossoverEnableParamRaw->load() > 0.5f });

    const int sideChannels = connected ? sidechain.getNumChannels() : 0;
    scopeFifo.setChannelCounts(channels, sideChannels);
    rawScopeFifo.setChannelCounts(channels, sideChannels);
    auto* left = main.getWritePointer(0);
    auto* right = channels == 2 ? main.getWritePointer(1) : nullptr;
    const auto* kickLeft = connected ? sidechain.getReadPointer(0) : nullptr;
    const auto* kickRight = sideChannels == 2 ? sidechain.getReadPointer(1) : kickLeft;
    const bool spectrum = spectrumCaptureEnabled.load(std::memory_order_relaxed);
    bool present = false;
    for (int n = 0; n < frames; ++n)
    {
        const float bass[] {left[n], right != nullptr ? right[n] : 0};
        const float kick = connected ? 0.5f * (kickLeft[n] + kickRight[n]) : 0;
        const auto result = v2Chain->process(bass, kick, connected);
        present = result.present;
        left[n] = result.bass[0];
        if (right != nullptr)
            right[n] = result.bass[1];

        if (connected)
        {
            const float alignedKickLow = processedKickLowpass.processSample(0, result.kick);
            const float processedBassLow = processedBassLowpass.processSample(0, result.processed);
            const bool onset = transientDetector.processSample(0.8f * alignedKickLow + 0.2f * result.kick);
            transientPunchMeter.pushSample(alignedKickLow, processedBassLow, onset);
            hitCapture.pushSample(result.processed, result.kick, onset);
            if (++scopeDecimationCounter >= scopeDecimationFactor)
            {
                scopeDecimationCounter = 0;
                scopeFifo.pushSample(result.processed, result.kick);
                rawScopeFifo.pushSample((bass[0] + bass[1]) / static_cast<float>(channels), kick);
            }
            if (spectrum)
                spectrumFifo.pushSample(left[n], right != nullptr ? right[n] : left[n],
                    result.kick, result.kick, channels, sideChannels);
        }
    }
    sidechainReferenceAvailable.store(present, std::memory_order_relaxed);
}
