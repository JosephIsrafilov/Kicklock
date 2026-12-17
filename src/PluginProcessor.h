#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>

#include "dsp/v2/FactoryPresets.h"
#include "dsp/v2/ScopeFrame.h"

namespace kicklock::v2 { class ProcessorChain; }

inline float normaliseBassDelayMs (float delayMs) noexcept
{
    constexpr float zeroSnap = 5.0e-4f;
    if (! std::isfinite (delayMs) || std::abs (delayMs) <= zeroSnap)
        return 0.0f;
    return std::clamp (delayMs, -20.0f, 20.0f);
}

inline juce::String formatSignedDelayMs (float delayMs)
{
    const float normalised = normaliseBassDelayMs (delayMs);
    if (normalised == 0.0f)
        return "0.00 ms";
    return (normalised > 0.0f ? "+" : "-") + juce::String (std::abs (normalised), 2) + " ms";
}

class KickLockAudioProcessor : public juce::AudioProcessor
{
public:
    KickLockAudioProcessor();
    ~KickLockAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isSidechainBusActive (const juce::AudioBuffer<float>& sidechainBuffer) const noexcept;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    juce::UndoManager parameterUndo;

public:
    juce::AudioProcessorValueTreeState apvts;
    juce::UndoManager& getUndoManager() noexcept { return parameterUndo; }
    bool undo();
    bool redo();
    juce::AudioProcessorParameter* getBypassParameter() const override;

    void applyFactoryPreset (int index);
    void triggerAutoAlignOnce() noexcept;
    bool readCompletedScope (kicklock::v2::ScopeFrame&) noexcept;
    bool readScopeFrame (kicklock::v2::ScopeFrame& frame) noexcept;
    int getV2LatencySamples() const noexcept;
    void syncV2HostLatency();
    bool isLatencyChangePending() const noexcept;
    bool isTransportPlaying() const noexcept;
    bool isTransportStateKnown() const noexcept;
    bool readSpectrum(kicklock::v2::SpectrumFrame&) noexcept;
    void setSpectrumEnabled(bool) noexcept;

    void selectCompareSlot (int slotIndex);
    void copyActiveCompareSlotToOther();
    int getActiveCompareSlot() const noexcept { return activeCompareSlot.load (std::memory_order_acquire); }

    bool isTempoAvailable() const noexcept { return tempoAvailable.load (std::memory_order_relaxed); }
    float getLatestBpm() const noexcept { return latestBpm.load (std::memory_order_relaxed); }

    bool getProView() const noexcept { return proView.load (std::memory_order_relaxed); }
    void setProView (bool value) noexcept { proView.store (value, std::memory_order_relaxed); }
    bool getLightTheme() const noexcept { return lightTheme.load (std::memory_order_relaxed); }
    void setLightTheme (bool value) noexcept { lightTheme.store (value, std::memory_order_relaxed); }
    float getUiScale() const noexcept { return uiScale.load (std::memory_order_relaxed); }
    void setUiScale (float scale) noexcept;
    bool getNegativeVZoom() const noexcept { return negativeVZoom.load (std::memory_order_relaxed); }
    void setNegativeVZoom (bool value) noexcept { negativeVZoom.store (value, std::memory_order_relaxed); }
    bool getShowGhost() const noexcept { return showGhost.load (std::memory_order_relaxed); }
    void setShowGhost (bool value) noexcept { showGhost.store (value, std::memory_order_relaxed); }
    bool getShowSum() const noexcept { return showSum.load (std::memory_order_relaxed); }
    void setShowSum (bool value) noexcept { showSum.store (value, std::memory_order_relaxed); }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    struct ParameterSnapshot
    {
        float delayMs = 0.0f;
        bool polarityInvert = false;
        bool phaseFilterEnabled = false;
        float phaseFilterFreqHz = 50.0f;
        float phaseFilterQ = 0.7f;
        int phaseFilterStageIndex = 0;
        bool crossoverEnabled = false;
        float crossoverFreqHz = 150.0f;
        kicklock::v2::ParameterValues v2Values = kicklock::v2::parameterDefaults;
    };

    void processV2Block (juce::AudioBuffer<float>& buffer, bool bypassed) noexcept;
    float readParameterValue (const char* id, float fallback) const;
    void setParameterValueWithGesture (const char* id, float value);
    ParameterSnapshot captureCurrentParameterSnapshot() const;
    void restoreParameterSnapshot (const ParameterSnapshot& snapshot);
    void initialiseCompareSlotsIfNeeded();
    void loadCompareSlotsFromState();
    void writeCompareSlotsToState();

    std::unique_ptr<kicklock::v2::ProcessorChain> v2Chain;

    std::atomic<float>* delayMsParam = nullptr;
    std::atomic<float>* polarityInvertParam = nullptr;
    std::atomic<float>* phaseFilterEnabledParam = nullptr;
    std::atomic<float>* rotatorFreqParam = nullptr;
    std::atomic<float>* rotatorQParam = nullptr;
    std::atomic<float>* rotatorStagesParam = nullptr;
    std::atomic<float>* crossoverEnableParam = nullptr;
    std::atomic<float>* crossoverFreqParam = nullptr;

    std::array<ParameterSnapshot, 2> compareSlots {};
    bool compareSlotsInitialised = false;
    std::atomic<int> activeCompareSlot { 0 };
    int currentProgramIndex = 0;

    std::atomic<bool> tempoAvailable { false };
    std::atomic<float> latestBpm { 0.0f };

    std::atomic<bool> proView { false };
    std::atomic<bool> lightTheme { false };
    std::atomic<float> uiScale { 1.0f };
    std::atomic<bool> negativeVZoom { false };
    std::atomic<bool> showGhost { true };
    std::atomic<bool> showSum { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KickLockAudioProcessor)
};
