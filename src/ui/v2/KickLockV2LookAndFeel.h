#pragma once
#include <JuceHeader.h>

namespace kicklock::ui::v2
{
struct Palette
{
    juce::Colour background, panel, border, text, muted, kick, bass, ghost, sum, add, clash, accent, duck, good;
};

class KickLockV2LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    KickLockV2LookAndFeel();
    void setLight(bool);
    const Palette& colours() const noexcept { return palette; }
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
private:
    Palette palette;
};

juce::Font font(float height, bool bold = false);
void panel(juce::Graphics&, juce::Rectangle<float>, const Palette&, float radius = 9);
void text(juce::Graphics&, const juce::String&, juce::Rectangle<int>, juce::Colour, float height,
          juce::Justification = juce::Justification::centredLeft, bool bold = false);
}
