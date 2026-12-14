#pragma once
#include "KickLockV2LookAndFeel.h"
#include "../Oscilloscope.h"
#include "../SpectrumAnalyzer.h"
#include "../../dsp/v2/ScopeFrame.h"

class KickLockAudioProcessor;

namespace kicklock::ui::v2
{
class ScopeView final : public juce::Component
{
public:
    ScopeView(KickLockAudioProcessor&, const KickLockV2LookAndFeel&);
    ~ScopeView() override;
    void setFrame(const kicklock::v2::ScopeFrame&);
    std::uint64_t displayedSequence() const noexcept { return frame.frameSeq; }
    juce::Rectangle<float> plotBounds() const;
    float markerX() const;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void syncPreferences();
private:
    void selectMode(ScopeViewMode);
    float timeX(float ms) const;
    float timeAt(float x) const;
    float markerMs() const;
    void updateDrag(float x);
    KickLockAudioProcessor& processor;
    const KickLockV2LookAndFeel& look;
    kicklock::v2::ScopeFrame frame {}, latest {};
    juce::TextButton ghost {"Ghost"}, sum {"Sum"}, zoom {"Neg vZoom"}, freeze {"Freeze"};
    float optimizeMs = 36;
    int sync = 0, duckMode = 0;
    bool dragging = false, hover = false;
    juce::Point<float> cursor;
    juce::ComboBox modeMenu;
    Oscilloscope rolling;
    std::unique_ptr<SpectrumAnalyzer> spectrum;
    double spectrumRate = 0;
    juce::ParameterAttachment marker, syncAttachment, duckAttachment, modeAttachment;
};
}
