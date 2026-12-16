#include "TestCommon.h"
#include "PluginEditor.h"
#include "ui/v2/ScopeView.h"
#include <set>

namespace
{
template<class Component = juce::Component>
Component* named(juce::Component& root, const juce::String& name)
{
    if (root.getName() == name)
        if (auto* result = dynamic_cast<Component*>(&root)) return result;
    for (auto* child : root.getChildren())
        if (auto* result = named<Component>(*child, name)) return result;
    return nullptr;
}

juce::MouseEvent mouse(juce::Component& target, juce::Point<float> point, juce::Point<float> start, bool down, bool drag = false)
{
    const auto now = juce::Time::getCurrentTime();
    return {juce::Desktop::getInstance().getMainMouseSource(), point,
        juce::ModifierKeys(down ? juce::ModifierKeys::leftButtonModifier : 0), 0, 0, 0, 0, 0,
        &target, &target, now, start, now, 1, drag};
}

bool click(juce::Component& root, const char* name, bool toggles = false)
{
    if (auto* button = named<juce::Button>(root, name))
    {
        if (toggles) button->setToggleState(!button->getToggleState(), juce::sendNotificationSync);
        else if (button->onClick) button->onClick();
        return true;
    }
    return false;
}

void set(KickLockAudioProcessor& p, const char* id, float value)
{
    auto* param = p.apvts.getParameter(id);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}
float get(KickLockAudioProcessor& p, const char* id) { return p.apvts.getRawParameterValue(id)->load(); }

std::vector<float> snapshotParams(KickLockAudioProcessor& p)
{
    std::vector<float> values;
    for (auto* base : p.getParameters())
        if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(base))
            values.push_back(param->getValue());
    return values;
}

kicklock::v2::ScopeFrame previewFrame()
{
    kicklock::v2::ScopeFrame f {};
    f.frameSeq = 10000;
    f.triggerSeq = 12;
    f.validSamples = kicklock::v2::kScopeSamples;
    f.triggerLocked = f.sidechainPresent = f.alignmentValid = f.sidechainDetected = true;
    f.windowMs = 115;
    f.coherence = 0.84f;
    f.thetaDeg = 64.2f;
    f.optimizeAtMs = 36;
    f.latencySamples = 4608;
    float peak = 0, dryPeak = 0;
    for (int i = 0; i < kicklock::v2::kScopeSamples; ++i)
    {
        const double t = (i - kicklock::v2::kScopePreTriggerSamples) * 0.115 / (kicklock::v2::kScopeSamples - 1);
        const double kick = t >= 0 ? 1.04 * std::exp(-t * 19) * std::sin(kTwoPi * (53 * t + 0.72 * (1 - std::exp(-t * 68)))) : 0;
        const double source = kTwoPi * (49 * t + 27 * t * t);
        const double envelope = (t < 0 ? 0.48 + 21 * t : 0.55 * std::exp(-t * 9) + 0.13);
        const double duck = t < 0 ? 1 : 1 - 0.58 * (1 - std::exp(-t * 500)) * std::exp(-t * 26);
        f.kick[size_t(i)] = float(kick);
        f.bassPre[size_t(i)] = float(envelope * (std::sin(source - 0.91) + 0.17 * std::sin(2 * source)));
        f.bassPost[size_t(i)] = float(duck * envelope * (std::sin(source + 0.43) + 0.14 * std::sin(2 * source)));
        f.sum[size_t(i)] = f.kick[size_t(i)] + f.bassPost[size_t(i)];
        f.duckGain[size_t(i)] = float(duck);
        peak = std::max(peak, std::abs(f.sum[size_t(i)]));
        dryPeak = std::max(dryPeak, std::abs(f.bassPre[size_t(i)] + f.kick[size_t(i)]));
    }
    f.sumPeakDb = juce::Decibels::gainToDecibels(peak);
    f.peakDeltaDb = f.sumPeakDb - juce::Decibels::gainToDecibels(dryPeak);
    f.overZeroDb = peak > 1;
    constexpr float coherences[] {0.87f, 0.64f, 0.33f, 0.80f, 0.57f, 0.79f, 0.72f, 0.84f};
    for (size_t i = 0; i < f.clashMap.size(); ++i)
        f.clashMap[i] = {coherences[i], i == 7 ? f.thetaDeg : -32.f + 14.f * float(i), f.sumPeakDb - 0.2f * float(i), true, unsigned(i + 1)};
    return f;
}
}

class GuiAcceptanceTests final : public juce::UnitTest
{
public:
    GuiAcceptanceTests() : juce::UnitTest("GuiAcceptance", "GuiAcceptance") {}
    void runTest() override
    {
        const juce::ScopedJuceInitialiser_GUI js;
        lifecycleAndViews();
        controls();
        valueFormattingAndLayout();
        liveScope();
        honestStatusAndSpectrum();
        screenshots();
    }
private:
    void lifecycleAndViews()
    {
        beginTest("Default SIMPLE view, PRO toggle invariance, six scales, and state persistence");
        KickLockAudioProcessor p;
        p.prepareToPlay(48000, 256);
        expect(!p.getProView(), "Fresh instance opens in SIMPLE mode");

        for (int pass = 0; pass < 3; ++pass)
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
            juce::Component::SafePointer<juce::Component> scope = named(*editor, "Trigger-Locked Oscilloscope");
            auto* scale = named<juce::ComboBox>(*editor, "UI Scale");
            auto* advanced = named(*editor, "Manual / Advanced Panel");
            expect(scope != nullptr && scale != nullptr && advanced != nullptr);
            if (!scope || !scale || !advanced) return;

            const auto paramsBefore = snapshotParams(p);
            const float factors[] {0.8f, 0.9f, 1.f, 1.25f, 1.5f, 1.75f};
            for (int i = 0; i < 6; ++i)
            {
                scale->setSelectedId(i + 1, juce::sendNotificationSync);
                if (pass == 0)
                {
                    expect(click(*editor, "SIMPLE"));
                    expectEquals(editor->getWidth(), juce::roundToInt(700 * factors[i]));
                    expectEquals(editor->getHeight(), juce::roundToInt(470 * factors[i]));
                }
                expect(click(*editor, "PRO"));
                expectEquals(editor->getWidth(), juce::roundToInt(920 * factors[i]));
                expectEquals(editor->getHeight(), juce::roundToInt(580 * factors[i]));
                expect(click(*editor, "Manual / Advanced", true));
                expect(advanced->isVisible());
                expectEquals(editor->getHeight(), juce::roundToInt(710 * factors[i]));
                auto* surface = named(*editor, "KickLock 2");
                expect(surface != nullptr && surface->getLocalBounds().contains(advanced->getBounds()));
                for (auto* child : advanced->getChildren())
                    expect(advanced->getLocalBounds().contains(child->getBounds()));
                expect(click(*editor, "Manual / Advanced", true));
                expect(!advanced->isVisible());
                expect(click(*editor, "SIMPLE"));
            }
            expect(snapshotParams(p) == paramsBefore, "Switching SIMPLE <-> PRO never changes any APVTS parameter");
            expect(click(*editor, "Dark"));
            expectEquals(int(p.getLightTheme()), (pass + 1) % 2);
            editor.reset();
            expect(scope == nullptr, "No child survives editor destruction");
        }

        // Simple Auto handles increasing amount without rewriting the legacy duck mode.
        {
            set(p, "v2_duck_mode", 0);
            set(p, "v2_duck_auto", 1);
            set(p, "v2_duck_amount", 0);
            p.setProView(false);
            KickLockAudioProcessorEditor editor(p);
            auto* duck = named<juce::Slider>(editor, "Duck Amount");
            expect(duck != nullptr);
            if (duck != nullptr)
            {
                duck->setValue(35.0, juce::sendNotificationSync);
                expectEquals(get(p, "v2_duck_mode"), 0.f, "SIMPLE Duck Amount never rewrites the legacy mode");
                expectEquals(get(p, "v2_duck_amount"), 35.f, "SIMPLE Duck Amount writes the amount");
                expectEquals(get(p, "v2_duck_auto"), 1.f, "The explicit Auto setting remains enabled");
            }
        }

        p.setProView(true);
        p.setNegativeVZoom(true);
        p.setShowGhost(false);
        p.setShowSum(true);
        juce::MemoryBlock state;
        p.getStateInformation(state);
        KickLockAudioProcessor restored;
        restored.setStateInformation(state.getData(), int(state.getSize()));
        expect(restored.getProView() && restored.getLightTheme() && std::abs(restored.getUiScale() - 1.75f) < 1.0e-5f
            && restored.getNegativeVZoom() && !restored.getShowGhost() && restored.getShowSum());
    }

    void controls()
    {
        beginTest("PRO APVTS segments, presets, compare and copy, marker gestures, undo/redo, bypass");
        KickLockAudioProcessor p;
        p.setProView(true);
        p.prepareToPlay(48000, 256);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* factory = named<juce::ComboBox>(*editor, "Factory Preset");
        auto* scope = named<kicklock::ui::v2::ScopeView>(*editor, "Trigger-Locked Oscilloscope");
        expect(factory && scope);
        if (!factory || !scope) return;
        expectEquals(factory->getNumItems(), 6);
        factory->setSelectedId(5, juce::sendNotificationSync);
        expectEquals(get(p, "v2_latency_mode"), 2.f);
        expect(click(*editor, "STUDIO"));
        expectEquals(get(p, "v2_latency_mode"), 0.f);
        expect(click(*editor, "FOLLOW"));
        expectEquals(get(p, "v2_align_mode"), 1.f);
        expect(click(*editor, "SUB-TAPER"));
        expectEquals(get(p, "v2_rotation_mode"), 1.f);
        expect(click(*editor, "STATIC"));
        expect(named(*editor, "Auto Align Once")->isVisible());
        expect(click(*editor, "Auto Align Once"));
        expect(click(*editor, "Bypass", true));
        expectEquals(get(p, "v2_bypass"), 1.f);
        expect(click(*editor, "Bypass", true));
        expectEquals(get(p, "v2_bypass"), 0.f);
        expect(click(*editor, "Ghost", true));
        expect(click(*editor, "Sum", true));
        expect(click(*editor, "Neg vZoom", true));
        expect(!p.getShowGhost() && p.getShowSum() && p.getNegativeVZoom());
        set(p, "v2_manual_phase_deg", 40);
        expect(click(*editor, "B"));
        set(p, "v2_manual_phase_deg", -30);
        expect(click(*editor, "A"));
        expectWithinAbsoluteError(get(p, "v2_manual_phase_deg"), 40.f, 0.0001f);
        expect(click(*editor, "Copy") && click(*editor, "B"));
        expectWithinAbsoluteError(get(p, "v2_manual_phase_deg"), 40.f, 0.0001f);
        set(p, "v2_optimize_at_sync", 0);
        set(p, "v2_optimize_at_ms", 36);
        p.apvts.copyState();
        p.getUndoManager().clearUndoHistory();
        const juce::Point<float> from(scope->markerX(), scope->plotBounds().getCentreY());
        const auto to = from + juce::Point<float>(97, 0);
        scope->mouseDown(mouse(*scope, from, from, true));
        scope->mouseDrag(mouse(*scope, to, from, true, true));
        scope->mouseUp(mouse(*scope, to, from, false, true));
        const auto moved = get(p, "v2_optimize_at_ms");
        expect(moved > 47 && moved < 52, "Optimize marker drag writes APVTS");
        expect(click(*editor, "Undo"));
        expectWithinAbsoluteError(get(p, "v2_optimize_at_ms"), 36.f, 0.01f);
        expect(click(*editor, "Redo"));
        expectWithinAbsoluteError(get(p, "v2_optimize_at_ms"), moved, 0.01f);
        auto* opt = named<juce::Slider>(*editor, "Optimize At");
        expect(opt != nullptr && std::abs(opt->getValue() - moved) < 0.01);
    }

    void valueFormattingAndLayout()
    {
        beginTest("Value units, scale labels, aligned main dials, and dimming");
        KickLockAudioProcessor p;
        p.setProView(true);
        KickLockAudioProcessorEditor editor(p);
        auto* scale = named<juce::ComboBox>(editor, "UI Scale");
        expect(scale != nullptr);
        if (scale != nullptr)
        {
            expectGreaterOrEqual(scale->getWidth(), 72);
            juce::Label layout;
            scale->getLookAndFeel().positionComboBoxText(*scale, layout);
            for (int i = 0; i < scale->getNumItems(); ++i)
            {
                const auto width = juce::GlyphArrangement::getStringWidthInt(layout.getFont(), scale->getItemText(i));
                expect(layout.getBorderSize().subtractedFrom(layout.getLocalBounds()).getWidth() >= width + 4,
                       "Scale item fits without truncation: " + scale->getItemText(i));
            }
        }
        const auto* threshold = named(editor, "Threshold Control");
        expect(threshold != nullptr && threshold->getHeight() == 77);
        if (threshold != nullptr)
            for (const auto* dialName : {"Optimize At Control", "ReTrigger Control", "Duck Amount Control", "Sub Mono Control"})
            {
                const auto* dial = named(editor, dialName);
                expect(dial != nullptr && dial->getY() == threshold->getY()
                    && dial->getWidth() == threshold->getWidth() && dial->getHeight() == threshold->getHeight(), dialName);
            }
        expect(click(editor, "Manual / Advanced", true));
        const auto checkValue = [&](const char* dialName, double value, const juce::String& expected)
        {
            auto* slider = named<juce::Slider>(editor, dialName);
            expect(slider != nullptr, dialName);
            if (slider != nullptr)
                expectEquals(slider->getTextFromValue(value), expected, dialName);
        };
        checkValue("Delay", 0, "0.00 ms");
        checkValue("Filter Freq", 50, "50 Hz");
        checkValue("Crossover Freq", 150, "150 Hz");
        checkValue("Sub-Taper Freq", 120.000009, "120 Hz");
        checkValue("Duck Crossover", 139.999995, "140 Hz");
        auto* phase = named<juce::Slider>(editor, "Manual Phase");
        expect(phase != nullptr && phase->getTextFromValue(64).endsWithChar(0x00b0));

        // Verify inactive controls dim when disabled in PRO mode.
        expect(named(editor, "Filter Freq Control")->getAlpha() < 0.6f);
        expect(named(editor, "Sub-Taper Freq Control")->getAlpha() < 0.6f);
        set(p, "v2_rotation_mode", 1);
        set(p, "allpass_enable", 1);
        editor.updateTelemetry(1.0);
        expect(named(editor, "Filter Freq Control")->getAlpha() > 0.9f);
        expect(named(editor, "Sub-Taper Freq Control")->getAlpha() > 0.9f);
    }

    void honestStatusAndSpectrum()
    {
        beginTest("Latest audio status stays truthful when waveform is held; Spectrum is Pro-only");
        using Scope = kicklock::ui::v2::ScopeView;
        using Status = Scope::PhaseStatus;
        KickLockAudioProcessor p;
        if (auto* sidechain = p.getBus(true, 1)) sidechain->enable(true);
        p.prepareToPlay(48000, 128);
        p.setProView(false);
        KickLockAudioProcessorEditor editor(p);
        auto* scope = named<Scope>(editor, "Trigger-Locked Oscilloscope");
        auto* displayChoice = named<juce::Button>(editor, "Frequency Spectrum");
        auto* summary = named<juce::Label>(editor, "Active processing modes");
        expect(scope != nullptr && displayChoice != nullptr && summary != nullptr);
        if (scope == nullptr || displayChoice == nullptr || summary == nullptr) return;
        expect(!displayChoice->isVisible());
        set(p, "v2_duck_mode", 0);
        set(p, "v2_duck_auto", 0);
        set(p, "v2_duck_amount", 69);
        editor.updateTelemetry(1.0);
        expectEquals(get(p, "v2_duck_mode"), 0.f, "Simple must never write hidden duck mode on automation");
        expect(summary->getText().contains("Duck Off"));
        expect(click(editor, "Auto", true));
        editor.updateTelemetry(2.0);
        expect(summary->getText().contains("Duck Auto (Low-Only)"));

        auto frame = previewFrame();
        frame.alignmentValid = frame.sidechainDetected = false;
        frame.triggerLocked = false;
        editor.displayScopeFrame(frame);
        expect(scope->phaseStatus() == Status::Inactive);
        frame.sidechainDetected = frame.triggerLocked = true;
        ++frame.frameSeq;
        editor.displayScopeFrame(frame);
        expect(scope->phaseStatus() == Status::KickDetected);
        frame.alignmentValid = true;
        ++frame.frameSeq;
        editor.displayScopeFrame(frame);
        expect(scope->phaseStatus() == Status::Aligned);
        const auto held = scope->displayedSequence();
        frame.triggerLocked = frame.alignmentValid = false;
        frame.alignmentRejected = true;
        ++frame.frameSeq;
        editor.displayScopeFrame(frame);
        expectEquals(scope->displayedSequence(), held);
        expect(scope->phaseStatus() == Status::Rejected, "Fresh rejection must not inherit the held waveform's alignment status");

        expect(click(editor, "PRO"));
        expect(displayChoice->isVisible());
        expect(click(editor, "Frequency Spectrum", true));
        expectEquals(displayChoice->getButtonText(), juce::String("Waveform"));
        auto* ghost = named(editor, "Ghost");
        expect(ghost != nullptr && !ghost->isVisible());
        expect(click(editor, "SIMPLE"));
        expect(!displayChoice->isVisible() && !displayChoice->getToggleState());
    }

    void liveScope()
    {
        beginTest("VBlank throttle, 60 Hz TripleBuffer, progressive frame, and Freeze");
        KickLockAudioProcessor p;
        p.setProView(true);
        p.setRateAndBufferSizeDetails(48000, 256);
        p.prepareToPlay(48000, 256);
        KickLockAudioProcessorEditor editor(p);
        auto* scope = named<kicklock::ui::v2::ScopeView>(editor, "Trigger-Locked Oscilloscope");
        expect(scope != nullptr);
        if (!scope) return;
        juce::AudioBuffer<float> audio(4, 256);
        juce::MidiBuffer midi;
        const auto render = [&](int offset)
        {
            for (int i = offset; i < offset + 120 * 256; i += 256)
            {
                for (int j = 0; j < 256; ++j)
                {
                    const float b = float(0.45 * std::sin(kTwoPi * 55 * (i + j) / 48000));
                    const double t = ((i + j) % 12000) / 48000.0;
                    const float k = float(std::exp(-t * 43) * std::sin(kTwoPi * 58 * t));
                    audio.setSample(0, j, b); audio.setSample(1, j, b);
                    audio.setSample(2, j, k); audio.setSample(3, j, k);
                }
                p.processBlock(audio, midi);
            }
        };
        render(0);
        expect(editor.updateTelemetry(1.0));
        expect(!editor.updateTelemetry(1.016) && editor.updateTelemetry(1.017));
        const auto beforeFreeze = scope->displayedSequence();
        expect(beforeFreeze > 0, "Audio thread published a frame consumed by the UI");
        const auto painted = editor.createComponentSnapshot(editor.getLocalBounds());
        expect(painted.isValid());
        expect(click(editor, "Freeze", true));
        render(120 * 256);
        expect(editor.updateTelemetry(2.0));
        expect(scope->displayedSequence() == beforeFreeze);
        expect(click(editor, "Freeze", true));
        expect(scope->displayedSequence() > beforeFreeze, "The latest frame becomes visible without waiting for more audio");
        render(240 * 256);
        expect(editor.updateTelemetry(3.0));
        expect(scope->displayedSequence() > beforeFreeze);
        auto partial = previewFrame();
        partial.frameSeq = 20000;
        partial.validSamples = 180;
        editor.displayScopeFrame(partial);
        expect(editor.createComponentSnapshot(editor.getLocalBounds()).isValid());
        int publishedIn100ms = 0;
        for (int b = 0; b < 19; ++b)
        {
            audio.clear();
            p.processBlock(audio, midi);
            kicklock::v2::ScopeFrame f {};
            if (p.readScopeFrame(f))
                ++publishedIn100ms;
        }
        expectGreaterOrEqual(publishedIn100ms, 4, "Scope publishes at ~60 Hz instead of ~8.7 Hz");
        p.releaseResources();
    }

    void screenshots()
    {
        beginTest("Reproducible native JUCE snapshots for SIMPLE and PRO views");
        const auto requested = juce::SystemStats::getEnvironmentVariable("KICKLOCK_UI_PREVIEW_DIR", {});
        if (requested.isEmpty()) return;
        const juce::File dir(requested);
        expect(dir.createDirectory().wasOk());
        KickLockAudioProcessor p;
        p.setShowGhost(true);
        p.setShowSum(true);
        p.setNegativeVZoom(true);
        set(p, "v2_duck_mode", 2);
        set(p, "v2_duck_amount", 40);
        set(p, "v2_sub_mono_enable", 1);
        KickLockAudioProcessorEditor editor(p);
        const auto save = [&](const char* filename, int expectedW, int expectedH, bool withWaveform = true)
        {
            auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.f);
            expectEquals(image.getWidth(), expectedW);
            expectEquals(image.getHeight(), expectedH);
            if (image.isValid() && image.getWidth() == expectedW && image.getHeight() == expectedH)
            {
                // Sample painted controls and the centre of the scope independently.
                // A few exact pixels hit backgrounds in multiple themes and are not a render test.
                const auto distinctColours = [&](juce::Rectangle<int> area)
                {
                    std::set<juce::uint32> colours;
                    for (int y = area.getY(); y < area.getBottom(); y += 3)
                        for (int x = area.getX(); x < area.getRight(); x += 3)
                            colours.insert(image.getPixelAt(x, y).getARGB());
                    return colours.size();
                };
                expect(distinctColours({32, 18, expectedW - 64, 47}) > 40,
                       juce::String(filename) + " renders the header and controls");
                if (withWaveform)
                    expect(distinctColours({expectedW / 7, expectedH / 4, expectedW * 5 / 7, expectedH / 4}) > 64,
                           juce::String(filename) + " renders the scope grid and active traces");
                expect(distinctColours({32, expectedH - 107, expectedW - 64, 84}) > 40,
                       juce::String(filename) + " renders the lower controls");
            }
            const auto file = dir.getChildFile(filename);
            juce::FileOutputStream output(file);
            expect(output.openedOk() && output.setPosition(0) && output.truncate().wasOk());
            expect(juce::PNGImageFormat().writeImageToStream(image, output));
            output.flush();
            expect(file.getSize() > 8000);
            logMessage("Preview: " + file.getFullPathName());
            return image;
        };

        // SIMPLE onboarding state (no kick yet)
        kicklock::v2::ScopeFrame waiting {};
        waiting.frameSeq = 1;
        waiting.windowMs = 115;
        waiting.sidechainPresent = false;
        editor.displayScopeFrame(waiting);
        const auto onboarding = save("simple_onboarding_dark.png", 700, 470, false);

        // Font rasterizers produce different numbers of blended colours.
        // Compare with the same empty scope after dismissing the onboarding
        // overlay, then look for the filled panel and both rows of text.
        const auto* scope = named<kicklock::ui::v2::ScopeView>(editor, "Trigger-Locked Oscilloscope");
        expect(scope != nullptr, "SIMPLE has a scope to place the onboarding card");
        if (scope != nullptr)
        {
            using Status = kicklock::ui::v2::ScopeView::PhaseStatus;
            expect(scope->phaseStatus() == Status::NoSidechain || scope->phaseStatus() == Status::Waiting);
            const auto plot = editor.getLocalArea(scope, scope->plotBounds().getSmallestIntegerContainer());
            waiting.bypassed = true;
            ++waiting.frameSeq;
            editor.displayScopeFrame(waiting);
            expect(scope->phaseStatus() == Status::Bypassed);
            const auto dismissed = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.f);

            const auto cx = plot.getCentreX(), cy = plot.getCentreY();
            // Probe an unlettered corner away from the Optimize At shading,
            // plus the neighbouring plot outside the rounded card.
            const juce::Rectangle<int> panelProbe { cx + 180, cy + 24, 25, 5 };
            const juce::Rectangle<int> outsideCard { cx + 235, cy + 24, 25, 5 };
            const juce::Rectangle<int> title { cx - 165, cy - 24, 330, 23 };
            const juce::Rectangle<int> subtitle { cx - 190, cy, 380, 23 };
            const auto region = panelProbe.getUnion(outsideCard).getUnion(title).getUnion(subtitle);
            expect(onboarding.isValid() && dismissed.isValid()
                   && plot.contains(region) && onboarding.getBounds().contains(region)
                   && dismissed.getBounds().contains(region), "onboarding probes are inside the rendered plot");
            if (onboarding.isValid() && dismissed.isValid()
                && plot.contains(region) && onboarding.getBounds().contains(region)
                && dismissed.getBounds().contains(region))
            {
                const auto addedBrightness = [&](int x, int y)
                {
                    return onboarding.getPixelAt(x, y).getBrightness() - dismissed.getPixelAt(x, y).getBrightness();
                };
                int paintedPanel = 0;
                for (int y = panelProbe.getY(); y < panelProbe.getBottom(); ++y)
                    for (int x = panelProbe.getX(); x < panelProbe.getRight(); ++x)
                    {
                        const auto inside = onboarding.getPixelAt(x, y).getBrightness();
                        const auto outside = onboarding.getPixelAt(x + outsideCard.getX() - panelProbe.getX(), y).getBrightness();
                        if (std::abs(addedBrightness(x, y)) > 0.015f && inside - outside > 0.015f)
                            ++paintedPanel;
                    }
                expectGreaterOrEqual(paintedPanel, 100, "onboarding paints a solid card over the empty scope");

                const auto inkColumns = [&](juce::Rectangle<int> area)
                {
                    int ink = 0;
                    for (int x = area.getX(); x < area.getRight(); ++x)
                        for (int y = area.getY(); y < area.getBottom(); ++y)
                            if (addedBrightness(x, y) > 0.18f)
                            {
                                ++ink;
                                break;
                            }
                    return ink;
                };
                expectGreaterThan(inkColumns(title), 45, "onboarding paints a legible title");
                expectGreaterThan(inkColumns(subtitle), 80, "onboarding paints the routing or trigger instructions");
            }
        }

        // SIMPLE active locked state
        editor.displayScopeFrame(previewFrame());
        save("simple_dark.png", 700, 470);
        expect(click(editor, "Dark"));
        save("simple_light.png", 700, 470);
        expect(click(editor, "Dark"));

        // PRO views
        expect(click(editor, "PRO"));
        save("pro_dark.png", 920, 580);
        expect(click(editor, "Manual / Advanced", true));
        save("pro_advanced_dark.png", 920, 710);
    }
};

static GuiAcceptanceTests guiAcceptanceTests;
