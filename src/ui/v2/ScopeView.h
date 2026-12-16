#pragma once
#include "KickLockV2LookAndFeel.h"
#include "../../dsp/v2/ScopeFrame.h"
#include <array>
#include <juce_dsp/juce_dsp.h>

class KickLockAudioProcessor;

namespace kicklock::ui::v2
{
class ScopeView final : public juce::Component
{
public:
    ScopeView(KickLockAudioProcessor&, const KickLockV2LookAndFeel&);
    ~ScopeView() override;
    void setFrame(const kicklock::v2::ScopeFrame&);
    void setCompactMode(bool compact);
    bool isCompactMode() const noexcept { return compactMode; }
    void setTriggerPulse(float pulse) noexcept { triggerPulse = pulse; }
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
    void updateSpectrum();
    enum class PhaseStatus { Bypassed, NoSidechain, Waiting, Manual, Aligned, Rejected, KickDetected, WideKickDetected, Inactive };
    PhaseStatus phaseStatus() const;
private:
    float timeX(float ms) const;
    float timeAt(float x) const;
    float markerMs() const;
    float effectiveMarkerMs() const;
    void updateDrag(float x);
    void ensureHatchTile(const Palette& p);
    void rebuildWaveCache(juce::Rectangle<int> plotPx, float pixelScale);
    void checkReactiveParameters();
    void syncViewControls();
    void paintSpectrum(juce::Graphics&, const Palette&, juce::Rectangle<float>);

    KickLockAudioProcessor& processor;
    const KickLockV2LookAndFeel& look;
    kicklock::v2::ScopeFrame frame {}, latest {}, latestLocked {};
    juce::TextButton ghost {"Ghost"}, sum {"Sum"}, zoom {"Neg vZoom"}, freeze {"Freeze"}, spectrumButton {"Spectrum"};
    static constexpr int spectrumOrder = 12;
    static constexpr std::size_t fftSize = std::size_t{1} << spectrumOrder;
    static_assert(fftSize == kicklock::v2::kSpectrumSamples);
    juce::dsp::FFT fft {spectrumOrder};
    juce::dsp::WindowingFunction<float> spectrumWindow {fftSize, juce::dsp::WindowingFunction<float>::hann, false};
    kicklock::v2::SpectrumFrame spectrumFrame {};
    std::array<float, 2 * fftSize> fftWork {};
    std::array<std::array<float, fftSize / 2 + 1>, 3> spectrumDb {};
    double spectrumRate = 0.0;
    bool spectrumActive = false;
    juce::Image waveCache, hatchTile;
    juce::Colour cachedHatchColour {};
    std::uint64_t cachedFrameSeq = 0;
    int cachedWidth = 0, cachedHeight = 0, cachedDuckMode = -1, cachedValidSamples = -1;
    float cachedScale = 0;
    bool cachedLight = false, cachedGhost = false, cachedSum = false, cachedZoom = false, cachedCompact = false;
    bool compactMode = false;
    bool allowRollingUntilNextHit = false;
    float triggerPulse = 0.0f;
    std::uint32_t lockedTriggerSeq = 0;
    std::array<float, 11> lastReactiveValues {};
    bool reactiveSeeded = false, autoDuckEnabled = false;
    float optimizeMs = 36;
    int sync = 0, duckMode = 0;
    bool dragging = false, hover = false;
    juce::Point<float> cursor;
    juce::ParameterAttachment marker, syncAttachment, duckAttachment, autoDuckAttachment;
};
}
