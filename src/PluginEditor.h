#pragma once
#include <JuceHeader.h>
#include "dsp/v2/ScopeFrame.h"

class KickLockAudioProcessor;

class KickLockAudioProcessorEditor final : public juce::AudioProcessorEditor
{
public:
    explicit KickLockAudioProcessorEditor(KickLockAudioProcessor&);
    ~KickLockAudioProcessorEditor() override;
    void resized() override;
    void paint(juce::Graphics&) override;
    void parentHierarchyChanged() override;

    // Shared entry points for the display callback and headless render tests.
    bool updateTelemetry(double timestampSeconds);
    void displayScopeFrame(const kicklock::v2::ScopeFrame&);
private:
    class Surface;
    KickLockAudioProcessor& processor;
    std::unique_ptr<Surface> surface;
    double lastUpdate = -1;
    juce::VBlankAttachment vblank;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(KickLockAudioProcessorEditor)
};
