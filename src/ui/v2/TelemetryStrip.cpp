#include "TelemetryStrip.h"
#include "../../PluginProcessor.h"

namespace kicklock::ui::v2
{
namespace
{
juce::Colour quality(float coherence, const Palette& p)
{
    return coherence >= 0.75f ? p.good : coherence >= 0.45f ? p.duck : p.clash;
}
juce::String signedValue(float value) { return (value >= 0 ? "+" : "") + juce::String(value, 1); }
}

TelemetryStrip::TelemetryStrip(KickLockAudioProcessor& p, const KickLockV2LookAndFeel& skin)
    : processor(p), look(skin),
      alignAttachment(*p.apvts.getParameter("v2_align_mode"), [this](float v) { autoAlign.setVisible(v >= 1.5f); }),
      bypassAttachment(*p.apvts.getParameter("v2_bypass"), [this](float) { updateStatus(); })
{
    setName("Diagnostics");
    for (size_t i = 0; i < clash.size(); ++i)
    {
        clash[i].look = &look;
        clash[i].index = int(i) + 1;
        clash[i].setName("Clash " + juce::String(int(i + 1)));
        clash[i].setTooltip("No kick captured");
        addAndMakeVisible(clash[i]);
    }
    autoAlign.setName("Auto Align Once");
    autoAlign.setTooltip("Measure four kicks and settle on one phase angle in Static mode");
    autoAlign.onClick = [this] { processor.triggerAutoAlignOnce(); };
    addChildComponent(autoAlign);
    alignAttachment.sendInitialUpdate();
    bypassAttachment.sendInitialUpdate();
}

void TelemetryStrip::ClashCell::setHit(kicklock::v2::ScopeFrame::ClashHit next)
{
    if (hit.seq == next.seq && hit.valid == next.valid && hit.thetaDeg == next.thetaDeg
        && hit.coherence == next.coherence && hit.sumPeakDb == next.sumPeakDb)
        return;
    hit = next;
    setTooltip(hit.seq == 0 ? juce::String("No kick captured") : "Hit " + juce::String(hit.seq)
        + (hit.valid ? "  /  " + signedValue(hit.thetaDeg) + juce::String::fromUTF8("°") : "  /  No phase estimate")
        + "  /  Peak " + juce::String(hit.sumPeakDb, 1) + " dBFS");
    repaint();
}

void TelemetryStrip::ClashCell::paint(juce::Graphics& g)
{
    const auto& p = look->colours();
    const auto color = hit.valid ? quality(hit.coherence, p) : p.muted;
    auto bounds = getLocalBounds().toFloat();
    g.setColour(color.withAlpha(hit.valid ? 0.22f : 0.08f));
    g.fillRoundedRectangle(bounds, 3);
    g.setColour(color.withAlpha(hit.valid ? 0.9f : 0.22f));
    g.fillRoundedRectangle(bounds.removeFromBottom(2), 1);
    text(g, juce::String(index), getLocalBounds(), hit.valid ? color : p.muted, 9.5f, juce::Justification::centred, true);
}

void TelemetryStrip::updateStatus()
{
    const auto* bus = processor.getBus(true, 1);
    const bool bypass = processor.apvts.getRawParameterValue("v2_bypass")->load() > 0.5f;
    const juce::String next = (bypass || frame.bypassed) ? "BYPASSED"
        : bus == nullptr || !bus->isEnabled() ? "NO SIDECHAIN"
        : frame.hasLastHit ? (frame.lastHitValid ? "LAST HIT" : frame.lastHitWide ? "WIDE KICK DETECTED" : "LOW CONFIDENCE")
        : !frame.sidechainPresent ? "WAITING FOR KICK"
        : frame.alignMode == 2 ? "MANUAL PHASE"
        : frame.alignmentValid ? ""
        : frame.alignmentRejected ? "LOW CONFIDENCE"
        : frame.sidechainDetected ? (frame.wideKick ? "WIDE KICK DETECTED" : "KICK DETECTED")
        : "NO ACTIVE ALIGNMENT";
    if (next != status)
    {
        status = next;
        repaint(573, 0, 174, getHeight());
    }
}

void TelemetryStrip::setFrame(const kicklock::v2::ScopeFrame& next)
{
    if (next.frameSeq == frame.frameSeq) return;
    const bool changed = frame.hasLastHit != next.hasLastHit || frame.lastHitValid != next.lastHitValid
        || frame.lastHitAngle != next.lastHitAngle || frame.lastHitCoherence != next.lastHitCoherence
        || int(frame.coherence * 100) != int(next.coherence * 100) || frame.thetaDeg != next.thetaDeg
        || frame.sumPeakDb != next.sumPeakDb || frame.peakDeltaDb != next.peakDeltaDb
        || frame.overZeroDb != next.overZeroDb || frame.rotationMode != next.rotationMode || frame.frameSeq == 0
        || frame.alignmentValid != next.alignmentValid || frame.alignMode != next.alignMode;
    const bool autoChanged = frame.autoAlignOnceActive != next.autoAlignOnceActive;
    frame = next;
    auto ordered = frame.clashMap;
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.seq < b.seq; });
    for (size_t i = 0; i < ordered.size(); ++i) clash[i].setHit(ordered[i]);
    if (autoChanged)
    {
        autoAlign.setButtonText(frame.autoAlignOnceActive ? "Collecting 4 hits..." : "Auto Align Once");
        autoAlign.setToggleState(frame.autoAlignOnceActive, juce::dontSendNotification);
        autoAlign.setEnabled(!frame.autoAlignOnceActive);
    }
    updateStatus();
    if (changed) { repaint(0, 0, 239, getHeight()); repaint(444, 0, 128, getHeight()); }
}

void TelemetryStrip::resized()
{
    for (size_t i = 0; i < clash.size(); ++i)
        clash[i].setBounds(250 + int(i) * 23, 21, 19, 16);
    autoAlign.setBounds(746, 11, 137, 24);
}

void TelemetryStrip::paint(juce::Graphics& g)
{
    const auto& p = look.colours();
    panel(g, getLocalBounds().toFloat(), p, 7);
    const auto caption = [&](const juce::String& title, int x) { text(g, title, {x, 4, 140, 14}, p.muted, 9.5f, juce::Justification::centredLeft, true); };
    const auto noValue = juce::String::fromUTF8("—");
    caption("COHERENCE", 13);
    const bool valid = frame.hasLastHit ? frame.lastHitValid : frame.alignmentValid;
    const float score = frame.hasLastHit ? frame.lastHitCoherence : frame.coherence;
    const float degrees = frame.hasLastHit ? frame.lastHitAngle : frame.thetaDeg;
    const auto coherence = juce::roundToInt(score * 100);
    text(g, valid ? juce::String(coherence) + "%" : noValue, {13, 17, 85, 23}, valid ? quality(score, p) : p.muted, 20, juce::Justification::centredLeft, true);
    caption("ALIGN ANGLE", 118);
    const auto angle = frame.rotationMode == 2 ? juce::String(juce::roundToInt(std::abs(degrees))) + juce::String::fromUTF8("° LIGHT")
                                               : signedValue(degrees) + juce::String::fromUTF8("°");
    text(g, (frame.alignMode == 2 || valid) && frame.frameSeq != 0 ? angle : noValue, {118, 18, 116, 22}, p.text, 16, juce::Justification::centredLeft, true);
    caption("CLASH MAP   /   LAST 8 HITS", 250);
    caption(juce::String::fromUTF8("SAMPLE PEAK  /  Δ"), 455);
    text(g, frame.frameSeq == 0 ? noValue : juce::String(frame.sumPeakDb, 1) + "  /  " + signedValue(frame.peakDeltaDb),
         {455, 18, 109, 22}, p.text, 15, juce::Justification::centredLeft, true);
    if (frame.overZeroDb)
    {
        g.setColour(p.clash.withAlpha(0.17f));
        g.fillRoundedRectangle(533, 5, 38, 13, 3);
        text(g, "OVER", {533, 4, 38, 14}, p.clash, 9.5f, juce::Justification::centred, true);
    }
    if (status.isNotEmpty())
    {
        g.setColour(p.duck.withAlpha(0.12f));
        g.fillRoundedRectangle(597, 12, 130, 22, 4);
        text(g, status, {597, 12, 130, 22}, p.duck, 10.5f, juce::Justification::centred, true);
    }
    g.setColour(p.border);
    for (int x : {103, 237, 442, 583}) g.drawVerticalLine(x, 8, 37);
}
}
