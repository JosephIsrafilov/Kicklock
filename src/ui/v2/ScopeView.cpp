#include "ScopeView.h"
#include "../../PluginProcessor.h"
#include "../../dsp/v2/DspMath.h"
#include "../../dsp/v2/MusicalTime.h"

namespace kicklock::ui::v2
{
using kicklock::v2::detail::choiceIndex;
using kicklock::v2::MusicalTime;
namespace
{
constexpr auto n = kicklock::v2::kScopeSamples;
constexpr float preRatio = float(kicklock::v2::kScopePreTriggerSamples) / float(n - 1);
constexpr std::array<const char*, 10> notes {"ms", "1/32", "1/16", "1/16d", "1/16t", "1/8", "1/8d", "1/8t", "1/4", "1/2"};
}

ScopeView::ScopeView(KickLockAudioProcessor& p, const KickLockV2LookAndFeel& skin)
    : processor(p), look(skin), rolling(p.scopeFifo, p.getTriggeredHitCapture()),
      marker(*p.apvts.getParameter("v2_optimize_at_ms"), [this](float v) { optimizeMs = v; repaint(); }),
      syncAttachment(*p.apvts.getParameter("v2_optimize_at_sync"), [this](float v) { sync = choiceIndex(v, 9); repaint(); }),
      duckAttachment(*p.apvts.getParameter("v2_duck_mode"), [this](float v) { duckMode = choiceIndex(v, 2); repaint(); }),
      modeAttachment(*p.apvts.getParameter("scopeViewMode"), [this](float v) {
          selectMode(scopeViewModeFromChoiceIndex(choiceIndex(v, 4)));
      })
{
    setName("Trigger-Locked Oscilloscope");
    for (auto* button : {&ghost, &sum, &zoom, &freeze})
    {
        button->setName(button->getButtonText());
        button->setClickingTogglesState(true);
        addAndMakeVisible(*button);
    }
    modeMenu.setName("Scope View");
    modeMenu.setTooltip("Choose how to compare the bass and kick");
    const auto choices = p.apvts.getParameter("scopeViewMode")->getAllValueStrings();
    for (int i = 0; i < choices.size(); ++i)
        modeMenu.addItem(choices[scopeViewModeToChoiceIndex(scopeViewModeFromUiIndex(i))], i + 1);
    modeMenu.onChange = [this] {
        const auto mode = scopeViewModeFromUiIndex(modeMenu.getSelectedItemIndex());
        modeAttachment.setValueAsCompleteGesture(float(scopeViewModeToChoiceIndex(mode)));
    };
    addAndMakeVisible(modeMenu);
    addChildComponent(rolling);
    modeAttachment.sendInitialUpdate();
    ghost.setTooltip("Show the unprocessed bass waveform");
    sum.setTooltip("Show Kick + Bass and highlight samples above 0 dBFS");
    zoom.setTooltip(juce::String::fromUTF8("Extend the vertical scale to ±2.0 (+6 dBFS)"));
    freeze.setTooltip("Hold the scope trace; diagnostics stay live");
    ghost.onClick = [this] { processor.setShowGhost(ghost.getToggleState()); repaint(); };
    sum.onClick = [this] { processor.setShowSum(sum.getToggleState()); repaint(); };
    zoom.onClick = [this] { processor.setNegativeVZoom(zoom.getToggleState()); repaint(); };
    freeze.onClick = [this] {
        const bool held = freeze.getToggleState();
        rolling.setFrozen(held);
        if (spectrum) spectrum->setFrozen(held);
        if (!held) setFrame(latest);
    };
    syncPreferences();
    marker.sendInitialUpdate();
    syncAttachment.sendInitialUpdate();
    duckAttachment.sendInitialUpdate();
}

ScopeView::~ScopeView()
{
    processor.setSpectrumCaptureEnabled(false);
    if (dragging) marker.endGesture();
}

void ScopeView::selectMode(ScopeViewMode mode)
{
    modeMenu.setSelectedItemIndex(uiIndexFromScopeViewMode(mode), juce::dontSendNotification);
    const bool triggered = mode == ScopeViewMode::Triggered;
    const bool fft = mode == ScopeViewMode::Spectrum;
    for (auto* button : {&ghost, &sum, &zoom}) button->setVisible(triggered);
    rolling.setVisible(!triggered && !fft);
    if (rolling.isVisible()) rolling.setViewMode(mode);
    if (fft && !spectrum)
    {
        spectrum = std::make_unique<SpectrumAnalyzer>(processor.spectrumFifo);
        spectrum->setName("Spectrum Analyzer");
        spectrum->setFrozen(freeze.getToggleState());
        addAndMakeVisible(*spectrum);
        spectrumRate = 0;
    }
    processor.setSpectrumCaptureEnabled(fft);
    if (!fft) spectrum.reset();
    syncPreferences();
    resized();
    repaint();
}

void ScopeView::syncPreferences()
{
    const auto rate = processor.getSampleRate();
    if (rolling.isVisible())
    {
        if (rate > 0) rolling.setTimebase(rate, processor.getScopeDecimationFactor());
        rolling.setTempoInfo(processor.getLatestBpm(), processor.isTempoAvailable());
    }
    if (spectrum && rate > 0 && rate != spectrumRate)
    {
        spectrumRate = rate;
        spectrum->setSampleRate(rate);
    }
    const bool changed = ghost.getToggleState() != processor.getShowGhost()
        || sum.getToggleState() != processor.getShowSum() || zoom.getToggleState() != processor.getNegativeVZoom();
    ghost.setToggleState(processor.getShowGhost(), juce::dontSendNotification);
    sum.setToggleState(processor.getShowSum(), juce::dontSendNotification);
    zoom.setToggleState(processor.getNegativeVZoom(), juce::dontSendNotification);
    if (changed) repaint();
}

void ScopeView::setFrame(const kicklock::v2::ScopeFrame& next)
{
    if (next.frameSeq > latest.frameSeq) latest = next;
    if (freeze.getToggleState() || next.frameSeq <= frame.frameSeq)
        return;
    // Hold the last onset-aligned capture between hits. Rolling frames are
    // useful before the first trigger, or after signal has gone away.
    if (frame.triggerLocked && !next.triggerLocked && next.sidechainPresent)
        return;
    frame = next;
    repaint();
}

void ScopeView::resized()
{
    modeMenu.setBounds(15, 10, 156, 26);
    const auto area = getLocalBounds().withTrimmedTop(40).reduced(6, 4);
    rolling.setBounds(area);
    if (spectrum) spectrum->setBounds(area);
    int x = getWidth() - 15;
    for (auto [button, width] : {std::pair{&freeze, 57}, {&zoom, 76}, {&sum, 48}, {&ghost, 53}})
    {
        x -= width;
        button->setBounds(x, 12, width, 22);
        x -= 5;
    }
}

juce::Rectangle<float> ScopeView::plotBounds() const
{
    return getLocalBounds().withTrimmedLeft(56).withTrimmedRight(18).withTrimmedTop(64).withTrimmedBottom(29).toFloat();
}

float ScopeView::timeX(float ms) const
{
    const auto plot = plotBounds();
    const float duration = frame.windowMs > 0 ? frame.windowMs : 115.f;
    return plot.getX() + plot.getWidth() * (preRatio + ms / duration);
}

float ScopeView::timeAt(float x) const
{
    const auto plot = plotBounds();
    return ((x - plot.getX()) / plot.getWidth() - preRatio) * (frame.windowMs > 0 ? frame.windowMs : 115.f);
}

float ScopeView::markerMs() const
{
    const auto bpm = processor.getLatestBpm();
    return float(MusicalTime::milliseconds(static_cast<MusicalTime::Unit>(sync), optimizeMs, bpm));
}

float ScopeView::markerX() const
{
    const auto p = plotBounds();
    return std::clamp(timeX(markerMs()), p.getX(), p.getRight());
}

void ScopeView::paint(juce::Graphics& g)
{
    const auto& p = look.colours();
    const auto plot = plotBounds();
    const float centre = plot.getCentreY(), extent = zoom.getToggleState() ? 2.f : 1.f;
    const auto y = [&](float sample) { return centre - plot.getHeight() * 0.5f * sample / extent; };
    const auto x = [&](int i) { return plot.getX() + plot.getWidth() * float(i) / float(n - 1); };
    panel(g, getLocalBounds().toFloat(), p);
    if (rolling.isVisible() || spectrum) return;
    text(g, frame.triggerLocked ? "ONSET LOCK" : "TIME DOMAIN", {240, 11, 110, 22}, p.muted, 10.5f);
    auto legend = [&](int start, juce::Colour colour, const char* title, int width)
    {
        g.setColour(colour);
        g.fillRoundedRectangle(float(start), 48, 11, 2, 1);
        text(g, title, {start + 17, 41, width, 16}, p.muted, 10.5f);
    };
    legend(16, p.kick, "KICK", 44);
    legend(83, p.bass, "BASS POST", 75);
    if (ghost.getToggleState()) legend(180, p.ghost, "BASS PRE", 67);
    if (sum.getToggleState()) legend(264, p.sum, "SUM", 44);
    if (duckMode != 0) legend(331, p.duck, "DUCK GAIN", 74);
    legend(584, p.add, "ADDITION", 72);
    legend(675, p.clash, "CANCELLATION", 96);
    text(g, "dBFS", {10, 51, 41, 16}, p.muted, 10.f);

    g.setColour(p.background);
    g.fillRect(plot);
    static const auto zero = juce::String::fromUTF8("−∞");
    static constexpr std::array zoomedLabels {"+6", "0", "", "0", "+6"};
    static constexpr std::array normalLabels {"0", "-6", "", "-6", "0"};
    const auto& labels = zoom.getToggleState() ? zoomedLabels : normalLabels;
    for (int tick = 0; tick < int(labels.size()); ++tick)
    {
        const auto screenY = y(extent * (1.f - 0.5f * static_cast<float>(tick)));
        g.setColour(p.border.interpolatedWith(p.muted, tick == 2 ? 0.48f : 0.05f));
        g.drawHorizontalLine(juce::roundToInt(screenY), plot.getX(), plot.getRight());
        const auto& label = tick == 2 ? zero : juce::String(labels[static_cast<size_t>(tick)]);
        text(g, label, {8, juce::roundToInt(screenY) - 7, 38, 14}, p.muted, 10.f, juce::Justification::centredRight);
    }
    for (int ms = -10; ms <= 100; ms += 10)
    {
        const float tx = timeX(float(ms));
        if (tx < plot.getX() || tx > plot.getRight()) continue;
        g.setColour(ms == 0 ? p.muted.withAlpha(0.75f) : p.border);
        g.drawVerticalLine(int(tx), plot.getY(), plot.getBottom());
        text(g, juce::String(ms) + (ms == 0 ? " ms" : ""), {int(tx) - 17, int(plot.getBottom()) + 4, 34, 16},
             ms == 0 ? p.text : p.muted, 10.5f, juce::Justification::centred, ms == 0);
    }

    {
        const juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(plot.getSmallestIntegerContainer());
        const int mode = choiceIndex(processor.apvts.getRawParameterValue("v2_latency_mode")->load(), 2);
        const bool energy16 = mode == 0 && processor.apvts.getRawParameterValue("v2_energy16")->load() > 0.5f
            && processor.apvts.getRawParameterValue("v2_align_mode")->load() == 0
            && processor.apvts.getRawParameterValue("v2_rotation_mode")->load() == 0;
        const float halfWindow = energy16 ? 30.f : mode == 0 ? 32.f : 16.f;
        const float ms = markerMs();
        const float left = std::clamp(timeX(std::max(0.f, ms - halfWindow)), plot.getX(), plot.getRight());
        const float right = std::clamp(timeX(ms + halfWindow), left, plot.getRight());
        g.setColour(p.accent.withAlpha(0.075f));
        g.fillRect(juce::Rectangle<float>(left, plot.getY(), right - left, plot.getHeight()));

        juce::Path constructive, destructive;
        for (int i = 1; i < n; ++i)
        {
            const float a = frame.kick[i], b = frame.bassPost[i];
            const float a0 = frame.kick[i - 1], b0 = frame.bassPost[i - 1];
            if ((a > 0) != (a0 > 0) || (b > 0) != (b0 > 0) || std::abs(a * b) < 0.0005f) continue;
            const auto overlap = [](float k, float bass) { return std::min(std::abs(k), std::abs(bass)); };
            auto& path = a * b > 0 ? constructive : destructive;
            const bool together = a * b > 0;
            const float low = together ? 0.f : -std::copysign(overlap(a, b), a);
            const float low0 = together ? 0.f : -std::copysign(overlap(a0, b0), a0);
            path.startNewSubPath(x(i - 1), y(low0));
            path.lineTo(x(i - 1), y(std::copysign(overlap(a0, b0), a0)));
            path.lineTo(x(i), y(std::copysign(overlap(a, b), a)));
            path.lineTo(x(i), y(low));
            path.closeSubPath();
        }
        g.setColour(p.add.withAlpha(0.22f));
        g.fillPath(constructive);
        if (!destructive.isEmpty())
        {
            const juce::Graphics::ScopedSaveState hatchClip(g);
            g.reduceClipRegion(destructive);
            g.setColour(p.clash.withAlpha(0.16f));
            g.fillRect(plot);
            g.setColour(p.clash.withAlpha(0.68f));
            for (float px = plot.getX() - plot.getHeight(); px < plot.getRight(); px += 6)
                g.drawLine(px, plot.getBottom(), px + plot.getHeight(), plot.getY(), 1);
        }
        const auto trace = [&](const auto& samples, juce::Colour colour, float width, bool dashed = false)
        {
            juce::Path path;
            const auto ordinate = [&](int i) {
                return dashed ? plot.getY() + 8 + (1 - samples[i]) * plot.getHeight() * 0.26f : y(samples[i]);
            };
            path.startNewSubPath(x(0), ordinate(0));
            for (int i = 1; i < n; ++i) path.lineTo(x(i), ordinate(i));
            g.setColour(colour);
            const juce::PathStrokeType pen(width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
            if (dashed)
            {
                juce::Path dashes;
                const float lengths[] {5, 5};
                pen.createDashedStroke(dashes, path, lengths, 2);
                g.fillPath(dashes);
            }
            else g.strokePath(path, pen);
        };
        if (ghost.getToggleState()) trace(frame.bassPre, p.ghost.withAlpha(0.35f), 1.3f);
        if (sum.getToggleState())
        {
            trace(frame.sum, p.sum.withAlpha(0.92f), 1.3f);
            g.setColour(p.clash);
            for (int i = 1; i < n; ++i)
                if (std::abs(frame.sum[i]) > 1.f || std::abs(frame.sum[i - 1]) > 1.f)
                    g.drawLine(x(i - 1), std::clamp(y(frame.sum[i - 1]), plot.getY() + 1, plot.getBottom() - 1),
                               x(i), std::clamp(y(frame.sum[i]), plot.getY() + 1, plot.getBottom() - 1), 2.1f);
        }
        trace(frame.kick, p.kick, 1.9f);
        trace(frame.bassPost, p.bass, 1.8f);
        if (duckMode != 0) trace(frame.duckGain, p.duck, 1.5f, true);
        g.setColour(p.accent);
        g.drawLine(markerX(), plot.getY(), markerX(), plot.getBottom(), 1.35f);
    }
    const auto badgeX = std::clamp(int(markerX()) + 7, int(plot.getX()) + 4, int(plot.getRight()) - 114);
    const juce::Rectangle<int> badge(badgeX, int(plot.getY()) + 7, 108, 19);
    g.setColour(p.panel);
    g.fillRoundedRectangle(badge.toFloat(), 4);
    text(g, juce::String("OPT  /  ") + (sync == 0 ? juce::String(optimizeMs, 1) + " ms" : notes[size_t(sync)]),
         badge, p.accent, 10.5f, juce::Justification::centred, true);

    if (hover && plot.contains(cursor))
    {
        const int i = std::clamp(juce::roundToInt((cursor.x - plot.getX()) / plot.getWidth() * (n - 1)), 0, n - 1);
        const float sample = sum.getToggleState() ? frame.sum[i] : frame.bassPost[i];
        const auto phaseProduct = frame.kick[i] * frame.bassPost[i];
        const auto phase = phaseProduct > 0.0005f ? "ADDING" : phaseProduct < -0.0005f ? "CANCELLING" : "NEUTRAL";
        g.setColour(p.muted.withAlpha(0.52f));
        g.drawVerticalLine(int(cursor.x), plot.getY(), plot.getBottom());
        g.drawHorizontalLine(int(cursor.y), plot.getX(), plot.getRight());
        const int tx = std::clamp(int(cursor.x) + 10, int(plot.getX()), int(plot.getRight()) - 211);
        const int ty = std::clamp(int(cursor.y) - 26, int(plot.getY()), int(plot.getBottom()) - 21);
        const juce::Rectangle<int> tip(tx, ty, 211, 21);
        panel(g, tip.toFloat(), p, 4);
        text(g, juce::String(timeAt(cursor.x), 1) + " ms  /  " + juce::String(juce::Decibels::gainToDecibels(std::abs(sample)), 1)
             + " dBFS  /  " + phase, tip.reduced(6, 0), p.text, 10.5f);
    }
}

void ScopeView::mouseMove(const juce::MouseEvent& e)
{
    cursor = e.position;
    hover = plotBounds().contains(cursor);
    setMouseCursor(hover && std::abs(cursor.x - markerX()) < 9 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    repaint();
}
void ScopeView::mouseExit(const juce::MouseEvent&) { hover = false; repaint(); }
void ScopeView::mouseDown(const juce::MouseEvent& e)
{
    if (!e.mods.isLeftButtonDown() || !plotBounds().contains(e.position) || std::abs(e.position.x - markerX()) > 9)
        return;
    processor.getUndoManager().beginNewTransaction("Move Optimize At");
    marker.beginGesture();
    dragging = true;
}
void ScopeView::updateDrag(float x)
{
    // Preserve both changes in the same undo transaction when leaving note sync.
    if (sync != 0) syncAttachment.setValueAsCompleteGesture(0);
    marker.setValueAsPartOfGesture(std::clamp(timeAt(x), 0.f, 80.f));
}
void ScopeView::mouseDrag(const juce::MouseEvent& e) { if (dragging) updateDrag(e.position.x); mouseMove(e); }
void ScopeView::mouseUp(const juce::MouseEvent&)
{
    if (dragging) { marker.endGesture(); dragging = false; }
}
}
