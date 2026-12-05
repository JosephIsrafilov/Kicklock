#pragma once
#include <JuceHeader.h>

class SegmentedModeSelector : public juce::Component,
                              private juce::ComboBox::Listener
{
public:
    SegmentedModeSelector();
    ~SegmentedModeSelector() override;

    juce::ComboBox& parameterCombo() noexcept { return parameterChoice; }
    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void comboBoxChanged (juce::ComboBox*) override;
    void syncButtons();

    juce::TextButton staticButton { "Static" };
    juce::TextButton dynamicButton { "Dynamic" };
    juce::ComboBox parameterChoice;
};

inline SegmentedModeSelector::SegmentedModeSelector()
{
    setName ("Correction Mode");
    setDescription ("Selects Static or Dynamic phase correction.");
    parameterChoice.addItem ("Static", 1);
    parameterChoice.addItem ("Dynamic", 2);
    parameterChoice.setSelectedItemIndex (0, juce::dontSendNotification);
    parameterChoice.addListener (this);
    addChildComponent (parameterChoice);

    for (auto* button : { &staticButton, &dynamicButton })
    {
        button->setWantsKeyboardFocus (true);
        addAndMakeVisible (*button);
    }
    staticButton.setTooltip ("Static: uses one fixed correction for the whole bass part. Best for basslines that stay mostly on one pitch.");
    dynamicButton.setTooltip ("Dynamic: learns repeatable kick/bass conflict States. MIDI and pitch are optional metadata; unknown conflicts use the safe Global path.");
    staticButton.setName ("Static correction mode");
    staticButton.setDescription ("Uses the manual and Analyze correction workflow.");
    dynamicButton.setName ("Dynamic correction mode");
    dynamicButton.setDescription ("Uses the learned Global and conflict-State correction workflow.");
    staticButton.onClick = [this] { parameterChoice.setSelectedItemIndex (0, juce::sendNotification); };
    dynamicButton.onClick = [this] { parameterChoice.setSelectedItemIndex (1, juce::sendNotification); };
    syncButtons();
}

inline SegmentedModeSelector::~SegmentedModeSelector()
{
    parameterChoice.removeListener (this);
}

inline void SegmentedModeSelector::comboBoxChanged (juce::ComboBox*)
{
    syncButtons();
}

inline void SegmentedModeSelector::syncButtons()
{
    const bool dynamic = parameterChoice.getSelectedItemIndex() == 1;
    auto style = [] (juce::TextButton& button, bool selected)
    {
        button.setToggleState (selected, juce::dontSendNotification);
        button.setColour (juce::TextButton::buttonColourId, selected ? juce::Colour (0xff2dd4bf) : juce::Colour (0xff171d23));
        button.setColour (juce::TextButton::textColourOffId, selected ? juce::Colours::black : juce::Colour (0xffedf2f7));
    };
    style (staticButton, ! dynamic);
    style (dynamicButton, dynamic);
    repaint();
}

inline void SegmentedModeSelector::resized()
{
    auto bounds = getLocalBounds().reduced (1);
    staticButton.setBounds (bounds.removeFromLeft (bounds.getWidth() / 2));
    dynamicButton.setBounds (bounds);
    parameterChoice.setBounds (getLocalBounds());
}

inline void SegmentedModeSelector::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (0xff2b3540));
    g.drawRoundedRectangle (getLocalBounds().toFloat(), 4.0f, 1.0f);
}
