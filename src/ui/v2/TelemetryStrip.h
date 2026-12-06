#pragma once
#include "KickLockV2LookAndFeel.h"
#include "../../dsp/v2/ScopeFrame.h"

class KickLockAudioProcessor;

namespace kicklock::ui::v2
{
class TelemetryStrip final : public juce::Component
{
public:
    TelemetryStrip(KickLockAudioProcessor&, const KickLockV2LookAndFeel&);
    void setFrame(const kicklock::v2::ScopeFrame&);
    void updateStatus();
    void paint(juce::Graphics&) override;
    void resized() override;
private:
    struct ClashCell final : juce::Component, juce::SettableTooltipClient
    {
        void paint(juce::Graphics&) override;
        void setHit(kicklock::v2::ScopeFrame::ClashHit);
        const KickLockV2LookAndFeel* look = nullptr;
        kicklock::v2::ScopeFrame::ClashHit hit {};
        int index = 0;
    };
    KickLockAudioProcessor& processor;
    const KickLockV2LookAndFeel& look;
    kicklock::v2::ScopeFrame frame {};
    juce::TextButton autoAlign {"Auto Align Once"};
    juce::String status;
    std::array<ClashCell, 8> clash;
    juce::ParameterAttachment alignAttachment, bypassAttachment;
};
}
