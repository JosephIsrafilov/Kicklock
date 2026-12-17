#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "dsp/v2/DspMath.h"
#include "dsp/v2/ProcessorChain.h"

#include <array>
#include <cmath>
#include <limits>

namespace
{
constexpr int kStateVersion = 2;

bool isValidFiniteString (const juce::var& value, double& out) noexcept
{
    if (value.isVoid() || value.isUndefined() || value.isObject() || value.isArray() || value.isBinaryData())
        return false;
    if (value.isBool())
    {
        out = static_cast<bool> (value) ? 1.0 : 0.0;
        return true;
    }
    if (value.isInt() || value.isInt64() || value.isDouble())
    {
        out = static_cast<double> (value);
        return std::isfinite (out);
    }
    const auto text = value.toString().trim().toLowerCase();
    if (text.isEmpty() || text.contains ("nan") || text.contains ("inf"))
        return false;
    const auto* ptr = text.toRawUTF8();
    char* end = nullptr;
    const double parsed = std::strtod (ptr, &end);
    if (end == ptr || *end != '\0' || ! std::isfinite (parsed))
        return false;
    out = parsed;
    return true;
}

float sanitizeParameterValue (juce::RangedAudioParameter& parameter, const juce::var& raw, float fallback) noexcept
{
    double parsed = 0.0;
    const auto range = parameter.getNormalisableRange();
    if (! isValidFiniteString (raw, parsed))
        return std::clamp (fallback, range.start, range.end);
    return std::clamp (static_cast<float> (parsed), range.start, range.end);
}

constexpr std::array<const char*, 15> kDiscreteParameterIds {
    "crossover_enable", "polarity_invert", "allpass_enable", "rotatorStages",
    "v2_align_mode", "v2_latency_mode", "v2_rotation_mode",
    "v2_optimize_at_sync", "v2_retrigger_sync", "v2_duck_mode",
    "v2_sub_mono_enable", "v2_peak_guard", "v2_listen_mode", "v2_bypass", "v2_duck_auto"
};
} // namespace

KickLockAudioProcessor::KickLockAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Main Input", juce::AudioChannelSet::stereo(), true)
                          .withInput ("Sidechain Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &parameterUndo, "PARAMETERS", createParameterLayout())
{
    v2Chain = std::make_unique<kicklock::v2::ProcessorChain> (*this);
    v2Chain->bind (apvts);

    delayMsParam = apvts.getRawParameterValue ("delay_ms");
    polarityInvertParam = apvts.getRawParameterValue ("polarity_invert");
    phaseFilterEnabledParam = apvts.getRawParameterValue ("allpass_enable");
    rotatorFreqParam = apvts.getRawParameterValue ("allpass_freq");
    rotatorQParam = apvts.getRawParameterValue ("rotatorQ");
    rotatorStagesParam = apvts.getRawParameterValue ("rotatorStages");
    crossoverEnableParam = apvts.getRawParameterValue ("crossover_enable");
    crossoverFreqParam = apvts.getRawParameterValue ("crossover_freq");
}

KickLockAudioProcessor::~KickLockAudioProcessor()
{
    v2Chain->stop();
}

juce::AudioProcessorValueTreeState::ParameterLayout KickLockAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    const auto signedMsText = [] (float value, int) { return formatSignedDelayMs (value); };
    const auto wholeHzText = [] (float value, int) { return juce::String (juce::roundToInt (value)) + " Hz"; };
    const auto qText = [] (float value, int) { return juce::String (value, 2); };

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "delay_ms", 1 }, "Delay",
        juce::NormalisableRange<float> (-20.0f, 20.0f, 0.01f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction (signedMsText)));

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "polarity_invert", 1 }, "Polarity Invert", false));

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "allpass_enable", 1 }, "Allpass Enable", false));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "allpass_freq", 1 }, "Allpass Frequency",
        juce::NormalisableRange<float> (20.0f, 500.0f, 0.0f, 0.35f), 50.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction (wholeHzText)));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "rotatorQ", 1 }, "Rotator Q",
        juce::NormalisableRange<float> (0.1f, 10.0f, 0.01f), 0.7f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction (qText)));

    layout.add (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "rotatorStages", 1 }, "Rotator Stages",
        juce::StringArray { "2", "3", "4" }, 0));

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "crossover_enable", 1 }, "Crossover Enable", false));

    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "crossover_freq", 1 }, "Crossover Frequency",
        juce::NormalisableRange<float> (40.0f, 500.0f, 0.0f, 0.35f), 150.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction (wholeHzText)));

    kicklock::v2::addParameters (layout);
    return layout;
}

void KickLockAudioProcessor::prepareToPlay (double sampleRate, int /*samplesPerBlock*/)
{
    tempoAvailable.store (false, std::memory_order_relaxed);
    latestBpm.store (0.0f, std::memory_order_relaxed);
    v2Chain->prepare (sampleRate, juce::jmax (1, getTotalNumOutputChannels()));
}

void KickLockAudioProcessor::releaseResources()
{
    v2Chain->stop();
}

bool KickLockAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mainIn = layouts.getMainInputChannelSet();
    const auto mainOut = layouts.getMainOutputChannelSet();
    const auto sidechainIn = layouts.inputBuses.size() > 1
                                 ? layouts.inputBuses[1]
                                 : juce::AudioChannelSet::disabled();

    if (mainIn.isDisabled() || mainOut.isDisabled())
        return false;

    const auto isMonoOrStereo = [] (const juce::AudioChannelSet& set) {
        return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo();
    };

    if (! isMonoOrStereo (mainIn) || ! isMonoOrStereo (mainOut) || mainIn != mainOut)
        return false;

    return sidechainIn.isDisabled() || isMonoOrStereo (sidechainIn);
}

bool KickLockAudioProcessor::isSidechainBusActive (const juce::AudioBuffer<float>& sidechainBuffer) const noexcept
{
    const auto* sidechainBus = getBus (true, 1);
    return sidechainBus != nullptr && sidechainBus->isEnabled() && sidechainBuffer.getNumChannels() > 0;
}

void KickLockAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processV2Block (buffer, false);
}

void KickLockAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    processV2Block (buffer, true);
}

void KickLockAudioProcessor::processV2Block (juce::AudioBuffer<float>& buffer, bool bypassed) noexcept
{
    const juce::ScopedNoDenormals noDenormals;
    auto main = getBusBuffer (buffer, false, 0);
    const auto sidechain = getBusBuffer (buffer, true, 1);
    const bool connected = isSidechainBusActive (sidechain);
    const int channels = main.getNumChannels();
    const int frames = main.getNumSamples();
    if (channels == 0 || frames == 0)
        return;

    double bpm = 120.0;
    bool hasTempo = false;
    using Transport = kicklock::v2::ProcessorChain::Transport;
    auto transport = Transport::Unknown;
    if (auto* play = getPlayHead())
        if (const auto position = play->getPosition())
        {
            // JUCE VST3 presents an engaged PositionInfo even for a null
            // native ProcessContext: 0 samples / 0 Hz becomes NaN seconds,
            // with both transport flags false. That is not a confirmed stop.
            const auto seconds = position->getTimeInSeconds();
            if (position->getIsPlaying() || position->getIsRecording())
                transport = Transport::Playing;
            else if (seconds && std::isfinite (*seconds))
                transport = Transport::Stopped;
            if (const auto value = position->getBpm(); value && *value > 0.0 && std::isfinite (*value))
            {
                bpm = *value;
                hasTempo = true;
            }
        }
    tempoAvailable.store (hasTempo, std::memory_order_relaxed);
    latestBpm.store (hasTempo ? static_cast<float> (bpm) : 0.0f, std::memory_order_relaxed);

    v2Chain->beginBlock (bpm, bypassed, {
        delayMsParam->load (std::memory_order_relaxed),
        rotatorFreqParam->load (std::memory_order_relaxed),
        rotatorQParam->load (std::memory_order_relaxed),
        crossoverFreqParam->load (std::memory_order_relaxed),
        2 + kicklock::v2::detail::choiceIndex (rotatorStagesParam->load (std::memory_order_relaxed), 2),
        polarityInvertParam->load (std::memory_order_relaxed) > 0.5f,
        phaseFilterEnabledParam->load (std::memory_order_relaxed) > 0.5f,
        crossoverEnableParam->load (std::memory_order_relaxed) > 0.5f
    }, transport);

    const int sideChannels = connected ? sidechain.getNumChannels() : 0;
    auto* left = main.getWritePointer (0);
    auto* right = channels == 2 ? main.getWritePointer (1) : nullptr;
    const auto* kickLeft = connected ? sidechain.getReadPointer (0) : nullptr;
    const auto* kickRight = sideChannels == 2 ? sidechain.getReadPointer (1) : kickLeft;

    for (int n = 0; n < frames; ++n)
    {
        // Keep invalid samples from poisoning recursive filters across blocks.
        const auto clean = [] (float x) noexcept { return std::isfinite (x) ? x : 0.0f; };
        const float bass[] { clean (left[n]), right != nullptr ? clean (right[n]) : 0.0f };
        const auto result = v2Chain->process (bass, connected ? clean (kickLeft[n]) : 0.0f,
                                             connected ? clean (kickRight[n]) : 0.0f, connected);
        left[n] = result.bass[0];
        if (right != nullptr)
            right[n] = result.bass[1];
    }
}

juce::AudioProcessorEditor* KickLockAudioProcessor::createEditor()
{
    return new KickLockAudioProcessorEditor (*this);
}

bool KickLockAudioProcessor::hasEditor() const { return true; }
const juce::String KickLockAudioProcessor::getName() const { return JucePlugin_Name; }
bool KickLockAudioProcessor::acceptsMidi() const { return false; }
bool KickLockAudioProcessor::producesMidi() const { return false; }
bool KickLockAudioProcessor::isMidiEffect() const { return false; }
double KickLockAudioProcessor::getTailLengthSeconds() const { return 0.0; }

juce::AudioProcessorParameter* KickLockAudioProcessor::getBypassParameter() const
{
    return apvts.getParameter ("v2_bypass");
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

void KickLockAudioProcessor::setUiScale (float scale) noexcept
{
    uiScale.store (std::isfinite (scale) ? std::clamp (scale, 0.8f, 1.75f) : 1.0f, std::memory_order_relaxed);
}

void KickLockAudioProcessor::triggerAutoAlignOnce() noexcept { v2Chain->triggerAutoAlignOnce(); }
int KickLockAudioProcessor::getV2LatencySamples() const noexcept { return v2Chain->latency(); }
void KickLockAudioProcessor::syncV2HostLatency() { v2Chain->syncHostLatency(); }
bool KickLockAudioProcessor::isLatencyChangePending() const noexcept { return v2Chain->latencyChangePending(); }
bool KickLockAudioProcessor::isTransportPlaying() const noexcept
{
    return v2Chain->transportState() == kicklock::v2::ProcessorChain::Transport::Playing;
}
bool KickLockAudioProcessor::isTransportStateKnown() const noexcept
{
    return v2Chain->transportState() != kicklock::v2::ProcessorChain::Transport::Unknown;
}
bool KickLockAudioProcessor::readSpectrum(kicklock::v2::SpectrumFrame& frame) noexcept { return v2Chain->readSpectrum(frame); }
void KickLockAudioProcessor::setSpectrumEnabled(bool enabled) noexcept { v2Chain->setSpectrumEnabled(enabled); }
bool KickLockAudioProcessor::readCompletedScope (kicklock::v2::ScopeFrame& frame) noexcept
{
    return v2Chain->readCompleted (frame);
}

bool KickLockAudioProcessor::readScopeFrame (kicklock::v2::ScopeFrame& frame) noexcept
{
    return v2Chain->readScope (frame);
}

int KickLockAudioProcessor::getNumPrograms() { return static_cast<int> (kicklock::v2::factoryPresets.size()); }
int KickLockAudioProcessor::getCurrentProgram() { return currentProgramIndex; }
void KickLockAudioProcessor::setCurrentProgram (int index) { applyFactoryPreset (index); }

const juce::String KickLockAudioProcessor::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, getNumPrograms())
               ? juce::String (kicklock::v2::factoryPresets[static_cast<std::size_t> (index)].name)
               : juce::String {};
}

void KickLockAudioProcessor::changeProgramName (int /*index*/, const juce::String& /*newName*/) {}

void KickLockAudioProcessor::applyFactoryPreset (int index)
{
    if (! juce::isPositiveAndBelow (index, getNumPrograms()))
        return;
    currentProgramIndex = index;
    ParameterSnapshot snapshot;
    snapshot.v2Values = kicklock::v2::factoryPresets[static_cast<std::size_t> (index)].values;
    apvts.copyState();
    parameterUndo.beginNewTransaction ("Factory preset");
    restoreParameterSnapshot (snapshot);
    apvts.copyState();
    parameterUndo.beginNewTransaction();
    initialiseCompareSlotsIfNeeded();
    compareSlots[static_cast<std::size_t> (getActiveCompareSlot())] = snapshot;
    writeCompareSlotsToState();
}

float KickLockAudioProcessor::readParameterValue (const char* id, float fallback) const
{
    if (auto* parameter = apvts.getParameter (id))
        return parameter->convertFrom0to1 (parameter->getValue());
    if (const auto* value = apvts.getRawParameterValue (id))
        return value->load (std::memory_order_relaxed);
    return fallback;
}

void KickLockAudioProcessor::setParameterValueWithGesture (const char* id, float value)
{
    if (auto* parameter = apvts.getParameter (id))
    {
        parameter->beginChangeGesture();
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
        parameter->endChangeGesture();
    }
}

KickLockAudioProcessor::ParameterSnapshot KickLockAudioProcessor::captureCurrentParameterSnapshot() const
{
    ParameterSnapshot snapshot;
    snapshot.delayMs = readParameterValue ("delay_ms", 0.0f);
    snapshot.polarityInvert = readParameterValue ("polarity_invert", 0.0f) > 0.5f;
    snapshot.phaseFilterEnabled = readParameterValue ("allpass_enable", 0.0f) > 0.5f;
    snapshot.phaseFilterFreqHz = readParameterValue ("allpass_freq", 50.0f);
    snapshot.phaseFilterQ = readParameterValue ("rotatorQ", 0.7f);
    snapshot.phaseFilterStageIndex = kicklock::v2::detail::choiceIndex (readParameterValue ("rotatorStages", 0.0f), 2);
    snapshot.crossoverEnabled = readParameterValue ("crossover_enable", 0.0f) > 0.5f;
    snapshot.crossoverFreqHz = readParameterValue ("crossover_freq", 150.0f);
    for (std::size_t i = 0; i < snapshot.v2Values.size(); ++i)
        snapshot.v2Values[i] = readParameterValue (kicklock::v2::parameterIds[i], kicklock::v2::parameterDefaults[i]);
    return snapshot;
}

void KickLockAudioProcessor::restoreParameterSnapshot (const ParameterSnapshot& snapshot)
{
    setParameterValueWithGesture ("delay_ms", snapshot.delayMs);
    setParameterValueWithGesture ("polarity_invert", snapshot.polarityInvert ? 1.0f : 0.0f);
    setParameterValueWithGesture ("allpass_enable", snapshot.phaseFilterEnabled ? 1.0f : 0.0f);
    setParameterValueWithGesture ("allpass_freq", snapshot.phaseFilterFreqHz);
    setParameterValueWithGesture ("rotatorQ", snapshot.phaseFilterQ);
    setParameterValueWithGesture ("rotatorStages", static_cast<float> (snapshot.phaseFilterStageIndex));
    setParameterValueWithGesture ("crossover_enable", snapshot.crossoverEnabled ? 1.0f : 0.0f);
    setParameterValueWithGesture ("crossover_freq", snapshot.crossoverFreqHz);
    for (std::size_t i = 0; i < snapshot.v2Values.size(); ++i)
        setParameterValueWithGesture (kicklock::v2::parameterIds[i], snapshot.v2Values[i]);
}

void KickLockAudioProcessor::initialiseCompareSlotsIfNeeded()
{
    if (compareSlotsInitialised)
        return;
    if (apvts.state.hasProperty ("compareSlot0DelayMs"))
    {
        loadCompareSlotsFromState();
        return;
    }
    compareSlots[0] = captureCurrentParameterSnapshot();
    compareSlots[1] = compareSlots[0];
    compareSlotsInitialised = true;
    writeCompareSlotsToState();
}

void KickLockAudioProcessor::loadCompareSlotsFromState()
{
    const auto readFinite = [] (const juce::ValueTree& state, const juce::Identifier& key,
                                float low, float high, float fallback) noexcept
    {
        if (! state.hasProperty (key))
            return std::clamp (fallback, low, high);
        double parsed = 0.0;
        if (! isValidFiniteString (state.getProperty (key), parsed))
            return std::clamp (fallback, low, high);
        return std::clamp (static_cast<float> (parsed), low, high);
    };

    const auto readSlot = [this, &readFinite] (int slot, const ParameterSnapshot& fallback)
    {
        const juce::String prefix = "compareSlot" + juce::String (slot);
        ParameterSnapshot snapshot = fallback;
        snapshot.delayMs = readFinite (apvts.state, prefix + "DelayMs", -20.0f, 20.0f, snapshot.delayMs);
        snapshot.polarityInvert = readFinite (apvts.state, prefix + "Polarity", 0.0f, 1.0f,
                                              snapshot.polarityInvert ? 1.0f : 0.0f) > 0.5f;
        snapshot.phaseFilterEnabled = readFinite (apvts.state, prefix + "PhaseEnabled", 0.0f, 1.0f,
                                                  snapshot.phaseFilterEnabled ? 1.0f : 0.0f) > 0.5f;
        snapshot.phaseFilterFreqHz = readFinite (apvts.state, prefix + "FreqHz", 20.0f, 500.0f, snapshot.phaseFilterFreqHz);
        snapshot.phaseFilterQ = readFinite (apvts.state, prefix + "Q", 0.1f, 10.0f, snapshot.phaseFilterQ);
        snapshot.phaseFilterStageIndex = kicklock::v2::detail::choiceIndex (
            readFinite (apvts.state, prefix + "StageIndex", 0.0f, 2.0f, static_cast<float> (snapshot.phaseFilterStageIndex)), 2);
        snapshot.crossoverEnabled = readFinite (apvts.state, prefix + "CrossoverEnabled", 0.0f, 1.0f,
                                                snapshot.crossoverEnabled ? 1.0f : 0.0f) > 0.5f;
        snapshot.crossoverFreqHz = readFinite (apvts.state, prefix + "CrossoverHz", 40.0f, 500.0f, snapshot.crossoverFreqHz);
        for (std::size_t i = 0; i < snapshot.v2Values.size(); ++i)
        {
            if (auto* parameter = apvts.getParameter (kicklock::v2::parameterIds[i]))
            {
                const auto range = parameter->getNormalisableRange();
                snapshot.v2Values[i] = readFinite (apvts.state, prefix + "_" + kicklock::v2::parameterIds[i],
                                                   range.start, range.end,
                                                   i == kicklock::v2::DuckAuto ? 0.0f : snapshot.v2Values[i]);
            }
        }
        return snapshot;
    };

    const auto current = captureCurrentParameterSnapshot();
    compareSlots[0] = readSlot (0, current);
    compareSlots[1] = readSlot (1, current);
    activeCompareSlot.store (kicklock::v2::detail::choiceIndex (
        readFinite (apvts.state, "compareActiveSlot", 0.0f, 1.0f, 0.0f), 1), std::memory_order_release);
    currentProgramIndex = kicklock::v2::detail::choiceIndex (
        readFinite (apvts.state, "currentProgramIndex", 0.0f, static_cast<float> (getNumPrograms() - 1),
                    static_cast<float> (currentProgramIndex)),
        getNumPrograms() - 1);
    compareSlotsInitialised = true;
}

void KickLockAudioProcessor::writeCompareSlotsToState()
{
    apvts.state.setProperty ("compareActiveSlot", activeCompareSlot.load (std::memory_order_acquire), nullptr);
    apvts.state.setProperty ("currentProgramIndex", currentProgramIndex, nullptr);

    for (int slot = 0; slot < 2; ++slot)
    {
        const auto& snapshot = compareSlots[static_cast<std::size_t> (slot)];
        const juce::String prefix = "compareSlot" + juce::String (slot);
        apvts.state.setProperty (juce::Identifier (prefix + "DelayMs"), snapshot.delayMs, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "Polarity"), snapshot.polarityInvert, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "PhaseEnabled"), snapshot.phaseFilterEnabled, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "FreqHz"), snapshot.phaseFilterFreqHz, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "Q"), snapshot.phaseFilterQ, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "StageIndex"), snapshot.phaseFilterStageIndex, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "CrossoverEnabled"), snapshot.crossoverEnabled, nullptr);
        apvts.state.setProperty (juce::Identifier (prefix + "CrossoverHz"), snapshot.crossoverFreqHz, nullptr);
        for (std::size_t i = 0; i < snapshot.v2Values.size(); ++i)
            apvts.state.setProperty (juce::Identifier (prefix + "_" + kicklock::v2::parameterIds[i]),
                                     snapshot.v2Values[i], nullptr);
    }
}

void KickLockAudioProcessor::selectCompareSlot (int slotIndex)
{
    initialiseCompareSlotsIfNeeded();
    const int target = juce::jlimit (0, 1, slotIndex);
    const int current = activeCompareSlot.load (std::memory_order_acquire);
    if (target == current)
        return;

    compareSlots[static_cast<std::size_t> (current)] = captureCurrentParameterSnapshot();
    apvts.copyState();
    parameterUndo.beginNewTransaction ("Compare slot");
    activeCompareSlot.store (target, std::memory_order_release);
    restoreParameterSnapshot (compareSlots[static_cast<std::size_t> (target)]);
    apvts.copyState();
    parameterUndo.beginNewTransaction();
    writeCompareSlotsToState();
}

void KickLockAudioProcessor::copyActiveCompareSlotToOther()
{
    initialiseCompareSlotsIfNeeded();
    const int current = activeCompareSlot.load (std::memory_order_acquire);
    const int other = 1 - current;
    compareSlots[static_cast<std::size_t> (current)] = captureCurrentParameterSnapshot();
    compareSlots[static_cast<std::size_t> (other)] = compareSlots[static_cast<std::size_t> (current)];
    writeCompareSlotsToState();
}

void KickLockAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    initialiseCompareSlotsIfNeeded();
    compareSlots[static_cast<std::size_t> (activeCompareSlot.load (std::memory_order_acquire))] =
        captureCurrentParameterSnapshot();
    writeCompareSlotsToState();

    auto state = apvts.copyState();
    state.setProperty ("stateVersion", kStateVersion, nullptr);
    state.setProperty ("uiViewMode", getProView() ? "pro" : "simple", nullptr);
    state.setProperty ("uiTheme", getLightTheme() ? "light" : "dark", nullptr);
    state.setProperty ("uiScale", getUiScale(), nullptr);
    state.setProperty ("negativeVZoom", getNegativeVZoom(), nullptr);
    state.setProperty ("showGhost", getShowGhost(), nullptr);
    state.setProperty ("showSum", getShowSum(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void KickLockAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 8)
        return;

    const auto payloadBytes = static_cast<std::uint32_t> (sizeInBytes - 8);
    const auto declaredLength = juce::ByteOrder::littleEndianInt (static_cast<const char*> (data) + 4);
    if (declaredLength == 0 || declaredLength > payloadBytes)
        return;

    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    auto restoredState = juce::ValueTree::fromXml (*xml);
    if (! restoredState.isValid())
        return;

    if (restoredState.hasProperty ("stateVersion"))
    {
        double parsedVersion = 0.0;
        if (! isValidFiniteString (restoredState.getProperty ("stateVersion"), parsedVersion)
            || parsedVersion != double (kStateVersion))
            return;
    }

    auto findParameterState = [&restoredState] (const juce::String& id) {
        for (const auto& child : restoredState)
            if (child.hasType ("PARAM") && child.getProperty ("id").toString() == id)
                return child;
        return juce::ValueTree {};
    };

    // Build a clean set containing only known, finite, clamped parameters so
    // stale or malformed XML never leaves non-finite values or leaks from a prior session.
    juce::ValueTree cleanState (apvts.state.getType());
    for (int i = 0; i < restoredState.getNumProperties(); ++i)
    {
        const auto name = restoredState.getPropertyName (i);
        cleanState.setProperty (name, restoredState.getProperty (name), nullptr);
    }

    for (auto* baseParam : getParameters())
    {
        auto* parameter = dynamic_cast<juce::RangedAudioParameter*> (baseParam);
        if (parameter == nullptr)
            continue;
        const auto id = parameter->getParameterID();
        const float defaultValue = parameter->convertFrom0to1 (parameter->getDefaultValue());
        auto existing = findParameterState (id);
        const bool hasProp = restoredState.hasProperty (id);
        const float safeValue = existing.isValid()
                                    ? sanitizeParameterValue (*parameter, existing.getProperty ("value"), defaultValue)
                                : hasProp
                                    ? sanitizeParameterValue (*parameter, restoredState.getProperty (id), defaultValue)
                                    : id == "v2_duck_auto" ? 0.0f : defaultValue;
        juce::ValueTree child ("PARAM");
        child.setProperty ("id", id, nullptr);
        child.setProperty ("value", safeValue, nullptr);
        cleanState.appendChild (child, nullptr);
        if (hasProp)
            cleanState.setProperty (id, safeValue, nullptr);
    }

    const auto readBool = [&cleanState] (const char* key, bool fallback) noexcept {
        if (! cleanState.hasProperty (key))
            return fallback;
        double parsed = 0.0;
        if (isValidFiniteString (cleanState.getProperty (key), parsed))
            return parsed > 0.5;
        const auto s = cleanState.getProperty (key).toString().trim().toLowerCase();
        if (s == "true") return true;
        if (s == "false") return false;
        return fallback;
    };

    double parsedScale = 1.0;
    const float safeScale = cleanState.hasProperty ("uiScale")
                                    && isValidFiniteString (cleanState.getProperty ("uiScale"), parsedScale)
                                ? static_cast<float> (parsedScale)
                                : 1.0f;

    setProView (cleanState.getProperty ("uiViewMode").toString() == "pro");
    setLightTheme (cleanState.getProperty ("uiTheme").toString() == "light");
    setUiScale (safeScale);
    setNegativeVZoom (readBool ("negativeVZoom", false));
    setShowGhost (readBool ("showGhost", true));
    setShowSum (readBool ("showSum", false));

    apvts.replaceState (cleanState);

    // Refresh host caches without emitting a false bypass, listen or mode change.
    for (const auto* id : kDiscreteParameterIds)
    {
        if (auto* parameter = apvts.getParameter (id))
        {
            const float value = parameter->convertFrom0to1 (parameter->getValue());
            const float normalised = parameter->convertTo0to1 (value);
            parameter->setValueNotifyingHost (normalised);
        }
    }

    apvts.copyState();
    parameterUndo.clearUndoHistory();

    compareSlotsInitialised = false;
    loadCompareSlotsFromState();
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new KickLockAudioProcessor();
}
