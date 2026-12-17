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
constexpr std::array<const char*, 11> reactiveParamIds {
    "v2_manual_phase_deg", "v2_duck_amount", "v2_duck_mode", "delay_ms",
    "polarity_invert", "allpass_enable", "allpass_freq", "crossover_enable",
    "v2_sub_mono_enable", "v2_bypass", "v2_duck_auto"
};
}

ScopeView::ScopeView(KickLockAudioProcessor& p, const KickLockV2LookAndFeel& skin)
    : processor(p), look(skin),
      marker(*p.apvts.getParameter("v2_optimize_at_ms"), [this](float v) { optimizeMs = v; repaint(); }),
      syncAttachment(*p.apvts.getParameter("v2_optimize_at_sync"), [this](float v) { sync = choiceIndex(v, 9); repaint(); }),
      duckAttachment(*p.apvts.getParameter("v2_duck_mode"), [this](float v) { duckMode = choiceIndex(v, 2); repaint(); }),
      autoDuckAttachment(*p.apvts.getParameter("v2_duck_auto"), [this](float v) { autoDuckEnabled = v > 0.5f; repaint(); })
{
    setName("Trigger-Locked Oscilloscope");
    for (auto* button : {&ghost, &sum, &zoom, &freeze})
    {
        button->setName(button->getButtonText());
        button->setClickingTogglesState(true);
        addAndMakeVisible(*button);
    }
    spectrumButton.setName("Frequency Spectrum");
    spectrumButton.setClickingTogglesState(true);
    spectrumButton.setTooltip("Switch between the triggered waveform and the live spectrum of the kick reference and mono-summed bass, before and after processing");
    spectrumButton.onClick = [this] { syncViewControls(); };
    addAndMakeVisible(spectrumButton);
    ghost.setTooltip("Show the unprocessed bass waveform");
    sum.setTooltip("Show Kick + Bass and highlight samples above 0 dBFS");
    zoom.setTooltip(juce::String::fromUTF8("Extend the vertical scale to ±2.0 (+6 dBFS)"));
    freeze.setTooltip("Hold the scope trace; diagnostics stay live");
    ghost.onClick = [this] { processor.setShowGhost(ghost.getToggleState()); repaint(); };
    sum.onClick = [this] { processor.setShowSum(sum.getToggleState()); repaint(); };
    zoom.onClick = [this] { processor.setNegativeVZoom(zoom.getToggleState()); repaint(); };
    freeze.onClick = [this] {
        if (!freeze.getToggleState())
        {
            if (latestLocked.frameSeq > frame.frameSeq)
                setFrame(latestLocked);
            else if (latest.frameSeq > frame.frameSeq)
            {
                allowRollingUntilNextHit = true;
                setFrame(latest);
            }
        }
    };
    syncPreferences();
    marker.sendInitialUpdate();
    syncAttachment.sendInitialUpdate();
    duckAttachment.sendInitialUpdate();
    autoDuckAttachment.sendInitialUpdate();
}

ScopeView::~ScopeView()
{
    if (spectrumActive) processor.setSpectrumEnabled(false);
    if (dragging) marker.endGesture();
}

void ScopeView::setCompactMode(bool compact)
{
    if (compactMode == compact)
        return;
    compactMode = compact;
    if (compactMode)
    {
        freeze.setToggleState(false, juce::dontSendNotification);
        spectrumButton.setToggleState(false, juce::dontSendNotification);
    }
    syncViewControls();
}

void ScopeView::syncViewControls()
{
    const bool active = !compactMode && spectrumButton.getToggleState();
    if (active != spectrumActive)
    {
        spectrumActive = active;
        spectrumRate = 0.0;
        processor.setSpectrumEnabled(active);
        if (dragging) { marker.endGesture(); dragging = false; }
        hover = false;
    }
    spectrumButton.setVisible(!compactMode);
    spectrumButton.setButtonText(spectrumActive ? "Waveform" : "Spectrum");
    for (auto* button : {&ghost, &sum, &zoom, &freeze})
        button->setVisible(!compactMode && !spectrumActive);
    resized();
    repaint();
}

void ScopeView::updateSpectrum()
{
    if (!spectrumActive || !processor.readSpectrum(spectrumFrame) || spectrumFrame.sampleRate <= 0.0)
        return;
    const bool resetSpectrum = spectrumRate != spectrumFrame.sampleRate;
    spectrumRate = spectrumFrame.sampleRate;
    const float decay = float(48.0 * fftSize / spectrumRate);
    const std::array inputs {&spectrumFrame.kick, &spectrumFrame.bassPre, &spectrumFrame.bassPost};
    for (size_t signal = 0; signal < inputs.size(); ++signal)
    {
        fftWork.fill(0.0f);
        std::copy(inputs[signal]->begin(), inputs[signal]->end(), fftWork.begin());
        spectrumWindow.multiplyWithWindowingTable(fftWork.data(), fftSize);
        fft.performFrequencyOnlyForwardTransform(fftWork.data(), true);
        for (size_t bin = 0; bin <= fftSize / 2; ++bin)
        {
            const float level = juce::Decibels::gainToDecibels(fftWork[bin] * (4.0f / float(fftSize)), -96.0f);
            auto& displayed = spectrumDb[signal][bin];
            displayed = resetSpectrum ? level : std::max(level, displayed - decay);
        }
    }
    repaint();
}

void ScopeView::paintSpectrum(juce::Graphics& g, const Palette& p, juce::Rectangle<float> plot)
{
    text(g, "FREQUENCY SPECTRUM", {30, 11, 260, 22}, p.text, 14.f, juce::Justification::centredLeft, true);
    text(g, "KICK", {56, 40, 68, 16}, p.kick, 10.5f);
    text(g, "BASS PRE", {127, 40, 88, 16}, p.ghost, 10.5f);
    text(g, "BASS POST", {218, 40, 94, 16}, p.bass, 10.5f);
    text(g, "MONO MONITOR  /  Hz", {320, 40, 180, 16}, p.muted, 10.5f);
    if (spectrumRate <= 0.0)
    {
        text(g, "Play audio to show the spectrum", plot.toNearestInt(), p.muted, 14.f, juce::Justification::centred);
        return;
    }
    const auto topHz = float(std::min(20000.0, spectrumRate * 0.5));
    if (topHz <= 20.f) return;
    const auto x = [&](float hz) { return plot.getX() + plot.getWidth() * std::log(hz / 20.f) / std::log(topHz / 20.f); };
    const auto y = [&](float db) { return plot.getBottom() - plot.getHeight() * (std::clamp(db, -96.f, 0.f) + 96.f) / 96.f; };
    g.setColour(p.background);
    g.fillRect(plot);
    for (int hz : {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000})
    {
        if (float(hz) > topHz) continue;
        const int at = juce::roundToInt(x(float(hz)));
        g.setColour(p.border);
        g.drawVerticalLine(at, plot.getY(), plot.getBottom());
        text(g, hz >= 1000 ? juce::String(hz / 1000) + "k" : juce::String(hz), {at - 18, int(plot.getBottom()) + 3, 36, 16}, p.muted, 10.f, juce::Justification::centred);
    }
    for (int db = 0; db >= -96; db -= 24)
    {
        const int at = juce::roundToInt(y(float(db)));
        g.setColour(p.border);
        g.drawHorizontalLine(at, plot.getX(), plot.getRight());
        text(g, juce::String(db), {6, at - 7, 44, 14}, p.muted, 10.f, juce::Justification::centredRight);
    }
    text(g, "dBFS", {9, 41, 40, 14}, p.muted, 10.f);
    const juce::Graphics::ScopedSaveState clip(g);
    g.reduceClipRegion(plot.getSmallestIntegerContainer());
    const std::array colours {p.kick, p.ghost.withAlpha(0.65f), p.bass};
    const float binHz = float(spectrumRate / double(fftSize));
    for (size_t signal = 0; signal < colours.size(); ++signal)
    {
        juce::Path trace;
        for (size_t bin = 1; bin <= fftSize / 2; ++bin)
        {
            const float hz = float(bin) * binHz;
            if (hz < 20.f) continue;
            if (hz > topHz) break;
            if (trace.isEmpty()) trace.startNewSubPath(x(hz), y(spectrumDb[signal][bin]));
            else trace.lineTo(x(hz), y(spectrumDb[signal][bin]));
        }
        g.setColour(colours[signal]);
        g.strokePath(trace, juce::PathStrokeType(1.35f));
    }
}

void ScopeView::checkReactiveParameters()
{
    bool changed = false;
    for (std::size_t i = 0; i < reactiveParamIds.size(); ++i)
    {
        const float value = processor.apvts.getRawParameterValue(reactiveParamIds[i])->load(std::memory_order_relaxed);
        if (reactiveSeeded && std::abs(value - lastReactiveValues[i]) > 1.0e-5f)
            changed = true;
        lastReactiveValues[i] = value;
    }
    reactiveSeeded = true;
    if (changed)
        allowRollingUntilNextHit = true;
}

void ScopeView::syncPreferences()
{
    checkReactiveParameters();
    const bool changed = ghost.getToggleState() != processor.getShowGhost()
        || sum.getToggleState() != processor.getShowSum() || zoom.getToggleState() != processor.getNegativeVZoom();
    ghost.setToggleState(processor.getShowGhost(), juce::dontSendNotification);
    sum.setToggleState(processor.getShowSum(), juce::dontSendNotification);
    zoom.setToggleState(processor.getNegativeVZoom(), juce::dontSendNotification);
    if (changed) repaint();
}

void ScopeView::setFrame(const kicklock::v2::ScopeFrame& next)
{
    if (next.frameSeq > latest.frameSeq)
    {
        const bool statusChanged = next.hasLastHit != latest.hasLastHit
            || next.lastHitValid != latest.lastHitValid || next.lastHitDelta != latest.lastHitDelta
            || next.sidechainPresent != latest.sidechainPresent
            || next.alignmentValid != latest.alignmentValid || next.alignMode != latest.alignMode
            || next.bypassed != latest.bypassed || next.triggerSeq != latest.triggerSeq
            || next.alignmentRejected != latest.alignmentRejected || next.sidechainDetected != latest.sidechainDetected
            || next.wideKick != latest.wideKick || next.triggerLocked != latest.triggerLocked || next.coherence != latest.coherence
            || next.peakDeltaDb != latest.peakDeltaDb;
        latest = next;
        if (compactMode && statusChanged) repaint();
    }
    if (next.triggerLocked && next.frameSeq > latestLocked.frameSeq) latestLocked = next;
    if (freeze.getToggleState() || next.frameSeq <= frame.frameSeq)
        return;
    checkReactiveParameters();
    // Hold the last onset-aligned capture between hits unless the user is
    // actively turning a tone/phase control (then show live rolling updates).
    if (frame.triggerLocked && !allowRollingUntilNextHit && (next.sidechainPresent || next.hasLastHit)
        && (!next.triggerLocked || (frame.validSamples == kicklock::v2::kScopeSamples
            && next.validSamples < kicklock::v2::kScopeSamples && !next.interrupted && next.alignMode == 0)))
        return;
    if (next.triggerLocked && next.triggerSeq != lockedTriggerSeq)
    {
        lockedTriggerSeq = next.triggerSeq;
        allowRollingUntilNextHit = false;
    }
    frame = next;
    repaint();
}

void ScopeView::resized()
{
    int x = getWidth() - 15;
    for (auto [button, width] : {std::pair{&spectrumButton, 77}, {&freeze, 57}, {&zoom, 76}, {&sum, 48}, {&ghost, 53}})
    {
        x -= width;
        button->setBounds(x, 12, width, 22);
        x -= 5;
    }
}

juce::Rectangle<float> ScopeView::plotBounds() const
{
    if (compactMode)
        return getLocalBounds().withTrimmedLeft(16).withTrimmedRight(16).withTrimmedTop(48).withTrimmedBottom(26).toFloat();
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

float ScopeView::effectiveMarkerMs() const
{
    const int mode = latest.frameSeq > 0 ? latest.latencyMode
        : choiceIndex(processor.apvts.getRawParameterValue("v2_latency_mode")->load(), 2);
    const float raw = markerMs();
    if (mode == 1) return std::min(raw, 32.f);
    if (mode == 2) return std::clamp(raw, 14.f, 30.f);
    return std::clamp(raw, 0.f, 80.f);
}

float ScopeView::markerX() const
{
    const auto p = plotBounds();
    return std::clamp(timeX(effectiveMarkerMs()), p.getX(), p.getRight());
}

void ScopeView::ensureHatchTile(const Palette& p)
{
    const auto colour = p.clash.withAlpha(0.62f);
    if (hatchTile.isValid() && cachedHatchColour == colour)
        return;
    cachedHatchColour = colour;
    hatchTile = juce::Image(juce::Image::ARGB, 8, 8, true);
    juce::Graphics tg(hatchTile);
    tg.setColour(p.clash.withAlpha(0.16f));
    tg.fillAll();
    tg.setColour(colour);
    tg.drawLine(-1.f, 8.f, 8.f, -1.f, 1.1f);
    tg.drawLine(-1.f, 0.f, 0.f, -1.f, 1.1f);
    tg.drawLine(7.f, 8.f, 8.f, 7.f, 1.1f);
}

void ScopeView::rebuildWaveCache(juce::Rectangle<int> plotPx, float pixelScale)
{
    const auto& p = look.colours();
    ensureHatchTile(p);
    const int w = std::max(1, juce::roundToInt(plotPx.getWidth() * pixelScale));
    const int h = std::max(1, juce::roundToInt(plotPx.getHeight() * pixelScale));
    if (!waveCache.isValid() || waveCache.getWidth() != w || waveCache.getHeight() != h)
        waveCache = juce::Image(juce::Image::ARGB, w, h, true);
    else
        waveCache.clear({0, 0, w, h});

    juce::Graphics g(waveCache);
    g.addTransform(juce::AffineTransform::scale(pixelScale));
    const auto localPlot = juce::Rectangle<float>(0, 0, float(plotPx.getWidth()), float(plotPx.getHeight()));
    const float centre = localPlot.getCentreY();
    const bool useZoom = !compactMode && zoom.getToggleState();
    float extent = useZoom ? 2.f : 1.f;
    if (compactMode && frame.triggerLocked && frame.validSamples == n)
    {
        // One shared scale preserves the level ratio and leaves headroom.
        float peak = 0;
        for (int i = 0; i < n; ++i)
            peak = std::max({peak, std::abs(frame.kick[i]), std::abs(frame.bassPost[i])});
        extent = std::max(0.125f, peak * 1.12f);
    }
    const auto y = [&](float sample) { return centre - localPlot.getHeight() * 0.5f * sample / extent; };
    const auto x = [&](int i) { return localPlot.getWidth() * float(i) / float(n - 1); };
    const float duration = frame.windowMs > 0 ? frame.windowMs : 115.f;
    const auto lx = [&](float ms) { return localPlot.getWidth() * (preRatio + ms / duration); };

    g.setColour(p.background);
    g.fillRect(localPlot);

    for (int tick = 0; tick < 5; ++tick)
    {
        const auto screenY = localPlot.getHeight() * 0.25f * static_cast<float>(tick);
        g.setColour(p.border.interpolatedWith(p.muted, tick == 2 ? 0.48f : 0.05f));
        g.drawHorizontalLine(juce::roundToInt(screenY), localPlot.getX(), localPlot.getRight());
    }
    for (int ms = -10; ms <= 100; ms += 10)
    {
        const float tx = lx(float(ms));
        if (tx < 0 || tx > localPlot.getRight()) continue;
        g.setColour(ms == 0 ? p.muted.withAlpha(0.75f) : p.border);
        g.drawVerticalLine(int(tx), 0, localPlot.getBottom());
    }

    const int count = std::clamp(frame.validSamples > 0 ? frame.validSamples : n, 0, n);
    if (count > 1)
    {
        juce::Path constructive, destructive;
        for (int i = 1; i < count; ++i)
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
        if (!compactMode && !destructive.isEmpty())
        {
            // Tiled fill avoids expensive Path clip-region tessellation on every frame.
            g.setTiledImageFill(hatchTile, 0, 0, 1.0f);
            g.fillPath(destructive);
        }

        const auto trace = [&](const auto& samples, juce::Colour colour, float width, bool dashed = false)
        {
            juce::Path path;
            const auto ordinate = [&](int i) {
                return dashed ? 8 + (1 - samples[i]) * localPlot.getHeight() * 0.26f : y(samples[i]);
            };
            path.startNewSubPath(x(0), ordinate(0));
            for (int i = 1; i < count; ++i) path.lineTo(x(i), ordinate(i));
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

        if (!compactMode && ghost.getToggleState()) trace(frame.bassPre, p.ghost.withAlpha(0.35f), 1.3f);
        if (!compactMode && sum.getToggleState())
        {
            trace(frame.sum, p.sum.withAlpha(0.92f), 1.3f);
            g.setColour(p.clash);
            for (int i = 1; i < count; ++i)
                if (std::abs(frame.sum[i]) > 1.f || std::abs(frame.sum[i - 1]) > 1.f)
                    g.drawLine(x(i - 1), std::clamp(y(frame.sum[i - 1]), 1.f, localPlot.getBottom() - 1),
                               x(i), std::clamp(y(frame.sum[i]), 1.f, localPlot.getBottom() - 1), 2.1f);
        }
        trace(frame.kick, p.kick, 1.9f);
        trace(frame.bassPost, p.bass, 1.8f);
        if (!compactMode && (duckMode != 0 || autoDuckEnabled)) trace(frame.duckGain, p.duck, 1.5f, true);
        if (count < n)
        {
            const float sweepX = x(count - 1);
            g.setColour(p.accent.withAlpha(0.55f));
            g.drawVerticalLine(juce::roundToInt(sweepX), 0.f, localPlot.getBottom());
        }
    }

    cachedFrameSeq = frame.frameSeq;
    cachedWidth = plotPx.getWidth();
    cachedHeight = plotPx.getHeight();
    cachedScale = pixelScale;
    cachedLight = (p.background.getBrightness() > 0.5f);
    cachedGhost = !compactMode && ghost.getToggleState();
    cachedSum = !compactMode && sum.getToggleState();
    cachedZoom = useZoom;
    cachedDuckMode = compactMode ? 0 : duckMode + (autoDuckEnabled ? 4 : 0);
    cachedCompact = compactMode;
    cachedValidSamples = count;
}

ScopeView::PhaseStatus ScopeView::phaseStatus() const
{
    if (processor.apvts.getRawParameterValue("v2_bypass")->load() > 0.5f || latest.bypassed)
        return PhaseStatus::Bypassed;
    if (const auto* bus = processor.getBus(true, 1); bus == nullptr || !bus->isEnabled())
        return PhaseStatus::NoSidechain;
    if (latest.hasLastHit) return latest.lastHitValid ? PhaseStatus::Aligned
        : latest.lastHitWide ? PhaseStatus::WideKickDetected : PhaseStatus::Rejected;
    if (!latest.sidechainPresent) return PhaseStatus::Waiting;
    if (latest.alignMode == 2) return PhaseStatus::Manual;
    if (latest.alignmentValid) return PhaseStatus::Aligned;
    if (latest.alignmentRejected) return PhaseStatus::Rejected;
    if (latest.sidechainDetected)
        return latest.wideKick ? PhaseStatus::WideKickDetected : PhaseStatus::KickDetected;
    return PhaseStatus::Inactive;
}

void ScopeView::paint(juce::Graphics& g)
{
    const auto& p = look.colours();
    const auto plot = plotBounds();
    const auto plotPx = plot.getSmallestIntegerContainer();
    const float extent = (!compactMode && zoom.getToggleState()) ? 2.f : 1.f;
    const float centre = plot.getCentreY();
    const auto y = [&](float sample) { return centre - plot.getHeight() * 0.5f * sample / extent; };
    const bool isLight = p.background.getBrightness() > 0.5f;
    const float pixelScale = juce::jlimit(1.0f, 3.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const int count = std::clamp(frame.validSamples > 0 ? frame.validSamples : n, 0, n);

    panel(g, getLocalBounds().toFloat(), p);
    g.setColour(p.accent);
    g.fillEllipse(16, 19, 6, 6);
    if (spectrumActive)
    {
        paintSpectrum(g, p, plot);
        return;
    }
    text(g, compactMode ? "PHASE LOCK SCOPE" : "TRIGGER-LOCKED SCOPE", {30, 11, 220, 22}, p.text, 14.f, juce::Justification::centredLeft, true);
    if (!compactMode)
        text(g, frame.triggerLocked ? "ONSET CAPTURE" : "TIME DOMAIN", {240, 11, 110, 22}, p.muted, 10.5f);

    auto legend = [&](int start, juce::Colour colour, const char* title, int width, int rowY = 41)
    {
        g.setColour(colour);
        g.fillRoundedRectangle(float(start), float(rowY + 7), 11, 2, 1);
        text(g, title, {start + 17, rowY, width, 16}, p.muted, 10.5f);
    };
    if (!compactMode)
    {
        legend(16, p.kick, "KICK", 44);
        legend(83, p.bass, "BASS POST", 75);
        if (ghost.getToggleState()) legend(180, p.ghost, "BASS PRE", 67);
        if (sum.getToggleState()) legend(264, p.sum, "SUM", 44);
        if ((duckMode != 0 || autoDuckEnabled)) legend(331, p.duck, "DUCK GAIN", 74);
        legend(584, p.add, "ADDITION", 72);
        legend(675, p.clash, "CANCELLATION", 96);
        text(g, "dBFS", {10, 51, 41, 16}, p.muted, 10.f);

        static const auto zero = juce::String::fromUTF8("−∞");
        static constexpr std::array zoomedLabels {"+6", "0", "", "0", "+6"};
        static constexpr std::array normalLabels {"0", "-6", "", "-6", "0"};
        const auto& labels = zoom.getToggleState() ? zoomedLabels : normalLabels;
        for (int tick = 0; tick < int(labels.size()); ++tick)
        {
            const auto screenY = y(extent * (1.f - 0.5f * static_cast<float>(tick)));
            const auto& label = tick == 2 ? zero : juce::String(labels[static_cast<size_t>(tick)]);
            text(g, label, {8, juce::roundToInt(screenY) - 7, 38, 14}, p.muted, 10.f, juce::Justification::centredRight);
        }
    }
    else
    {
        legend(16, p.kick, "KICK", 44, 29);
        legend(74, p.bass, "BASS", 44, 29);
        legend(132, p.add, "ADDING", 50, 29);
        if (frame.triggerLocked && count == n) text(g, "AUTO SCALE", {201, 29, 87, 16}, p.muted, 10.f);
    }

    for (int ms = compactMode ? 0 : -10; ms <= 100; ms += (compactMode ? 20 : 10))
    {
        const float tx = timeX(float(ms));
        if (tx < plot.getX() || tx > plot.getRight()) continue;
        text(g, juce::String(ms) + (ms == 0 ? " ms" : ""), {int(tx) - 18, int(plot.getBottom()) + 4, 36, 16},
             ms == 0 ? p.text : p.muted, 10.5f, juce::Justification::centred, ms == 0);
    }

    const bool cacheDirty = !waveCache.isValid()
        || cachedFrameSeq != frame.frameSeq
        || cachedWidth != plotPx.getWidth()
        || cachedHeight != plotPx.getHeight()
        || std::abs(cachedScale - pixelScale) > 0.01f
        || cachedLight != isLight
        || cachedGhost != (!compactMode && ghost.getToggleState())
        || cachedSum != (!compactMode && sum.getToggleState())
        || cachedZoom != (!compactMode && zoom.getToggleState())
        || cachedDuckMode != (compactMode ? 0 : duckMode + (autoDuckEnabled ? 4 : 0))
        || cachedCompact != compactMode
        || cachedValidSamples != count;
    if (cacheDirty)
        rebuildWaveCache(plotPx, pixelScale);

    g.drawImage(waveCache, plotPx.toFloat());

    {
        const juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(plotPx);
        const int mode = latest.frameSeq > 0 ? latest.latencyMode
        : choiceIndex(processor.apvts.getRawParameterValue("v2_latency_mode")->load(), 2);
        const float ms = effectiveMarkerMs();
        float leftMs = 0.f, rightMs = 0.f;
        if (mode == 2) { leftMs = 3.5f; rightMs = ms; }
        else
        {
            const float halfWindow = mode == 0 ? 32.f : 16.f;
            leftMs = std::max(0.f, ms - halfWindow);
            rightMs = std::min(mode == 0 ? 80.f : 32.f, ms + halfWindow);
        }
        const float left = std::clamp(timeX(leftMs), plot.getX(), plot.getRight());
        const float right = std::clamp(timeX(rightMs), left, plot.getRight());
        g.setColour(p.accent.withAlpha(0.085f));
        g.fillRect(juce::Rectangle<float>(left, plot.getY(), right - left, plot.getHeight()));
        g.setColour(p.accent);
        g.drawLine(markerX(), plot.getY(), markerX(), plot.getBottom(), 1.35f);
    }

    const int mode = latest.frameSeq > 0 ? latest.latencyMode
        : choiceIndex(processor.apvts.getRawParameterValue("v2_latency_mode")->load(), 2);
    const float rawMs = markerMs();
    juce::String badgeText;
    if (sync != 0)
        badgeText = juce::String("OPT  /  ") + notes[size_t(sync)];
    else if (mode == 1 && rawMs > 32.05f)
        badgeText = "OPT  /  32.0 ms (MAX)";
    else if (mode == 2)
        badgeText = "OPT  /  LIVE " + juce::String(effectiveMarkerMs(), 1) + " ms";
    else
        badgeText = "OPT  /  " + juce::String(rawMs, 1) + " ms";

    const int badgeW = std::max(108, juce::roundToInt(badgeText.length() * 6.4f) + 18);
    const auto badgeX = std::clamp(int(markerX()) + 7, int(plot.getX()) + 4, int(plot.getRight()) - badgeW - 4);
    const juce::Rectangle<int> badge(badgeX, int(plot.getY()) + 7, badgeW, 19);
    g.setColour(p.panel.withAlpha(0.92f));
    g.fillRoundedRectangle(badge.toFloat(), 4);
    g.setColour(p.border);
    g.drawRoundedRectangle(badge.toFloat().reduced(0.5f), 4, 1);
    text(g, badgeText, badge, p.accent, 10.2f, juce::Justification::centred, true);

    if (compactMode)
    {
        const auto status = phaseStatus();
        const bool isBypassed = status == PhaseStatus::Bypassed;
        const bool noBus = status == PhaseStatus::NoSidechain;
        const bool waiting = status == PhaseStatus::Waiting;

        juce::String pillText;
        juce::Colour pillColour = p.muted;
        switch (status)
        {
            case PhaseStatus::Bypassed: pillText = "BYPASSED"; pillColour = p.duck; break;
            case PhaseStatus::NoSidechain: pillText = "NO SIDECHAIN"; break;
            case PhaseStatus::Waiting: pillText = "WAITING FOR KICK"; pillColour = p.duck; break;
            case PhaseStatus::Manual: pillText = "MANUAL PHASE"; break;
            case PhaseStatus::Aligned:
                pillColour = p.good;
                {
                    const float quality = latest.hasLastHit ? latest.lastHitCoherence : latest.coherence;
                    const float delta = latest.hasLastHit ? latest.lastHitDelta : latest.peakDeltaDb;
                    pillText = juce::String::fromUTF8(latest.hasLastHit ? "LAST HIT  ·  " : "ALIGNED  ·  ")
                        + juce::String(juce::roundToInt(quality * 100.f)) + "%";
                    if (std::isfinite(delta) && delta > -40.f)
                        pillText += juce::String::fromUTF8("   Δ ") + juce::String(delta >= 0 ? "+" : "") + juce::String(delta, 1) + " dB";
                }
                break;
            case PhaseStatus::Rejected: pillText = "LOW CONFIDENCE"; pillColour = p.duck; break;
            case PhaseStatus::KickDetected: pillText = "KICK DETECTED"; pillColour = p.duck; break;
            case PhaseStatus::WideKickDetected: pillText = "WIDE KICK DETECTED"; pillColour = p.duck; break;
            case PhaseStatus::Inactive: pillText = "NO ACTIVE ALIGNMENT"; break;
        }

        const int pillW = std::max(118, juce::roundToInt(pillText.length() * 6.8f) + (isBypassed || noBus || waiting ? 22 : 34));
        const juce::Rectangle<int> pill(getWidth() - pillW - 16, 12, pillW, 24);
        g.setColour(pillColour.withAlpha(0.14f + (pillColour == p.good ? 0.14f * triggerPulse : 0.f)));
        g.fillRoundedRectangle(pill.toFloat(), 12);
        g.setColour(pillColour.withAlpha(0.55f + 0.35f * triggerPulse));
        g.drawRoundedRectangle(pill.toFloat().reduced(0.5f), 12, 1);
        int textX = pill.getX() + 10;
        if (!isBypassed && !noBus && !waiting)
        {
            const float dotSize = 6.f + 2.5f * triggerPulse;
            g.setColour(pillColour.interpolatedWith(p.accent, triggerPulse * 0.6f));
            g.fillEllipse(float(pill.getX() + 11) - dotSize * 0.5f + 3.f, float(pill.getCentreY()) - dotSize * 0.5f, dotSize, dotSize);
            textX += 13;
        }
        text(g, pillText, {textX, pill.getY(), pill.getRight() - textX - 8, pill.getHeight()}, pillColour, 11.f, juce::Justification::centred, true);

        if (!isBypassed && (noBus || waiting))
        {
            const juce::Rectangle<float> card(0, 0, std::min(430.f, plot.getWidth() - 32.f), 68.f);
            const auto placed = card.withCentre(plot.getCentre());
            g.setColour(p.background.withAlpha(0.62f));
            g.fillRect(plot);
            g.setColour(p.panel.withAlpha(0.95f));
            g.fillRoundedRectangle(placed, 9);
            g.setColour(p.border);
            g.drawRoundedRectangle(placed.reduced(0.5f), 9, 1);
            const juce::String title = noBus ? "No Kick Sidechain Connected" : "Waiting for Kick Hits";
            const juce::String subtitle = noBus
                ? juce::String("Insert KickLock on the bass track, then route your kick to its sidechain.")
                : juce::String("Play your loop or lower Threshold until the trigger LED flashes.");
            text(g, title, placed.toNearestInt().withTrimmedTop(11).withHeight(22), p.text, 13.5f, juce::Justification::centred, true);
            text(g, subtitle, placed.toNearestInt().withTrimmedTop(35).withTrimmedLeft(14).withTrimmedRight(14).withHeight(20), p.muted, 11.f, juce::Justification::centred);
        }
    }

    if (hover && plot.contains(cursor))
    {
        const int i = std::clamp(juce::roundToInt((cursor.x - plot.getX()) / plot.getWidth() * (n - 1)), 0, n - 1);
        const float sample = (!compactMode && sum.getToggleState()) ? frame.sum[i] : frame.bassPost[i];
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
    const bool nextHover = !spectrumActive && plotBounds().contains(e.position);
    const bool moved = (nextHover != hover) || (nextHover && e.position != cursor);
    cursor = e.position;
    hover = nextHover;
    setMouseCursor(hover && std::abs(cursor.x - markerX()) < 9 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
    if (moved)
        repaint();
}
void ScopeView::mouseExit(const juce::MouseEvent&)
{
    if (hover)
    {
        hover = false;
        repaint();
    }
}
void ScopeView::mouseDown(const juce::MouseEvent& e)
{
    if (spectrumActive || !e.mods.isLeftButtonDown() || !plotBounds().contains(e.position) || std::abs(e.position.x - markerX()) > 9)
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
