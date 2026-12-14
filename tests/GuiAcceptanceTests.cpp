#include "TestCommon.h"
#include "PluginEditor.h"
#include "ui/v2/ScopeView.h"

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
        // Synchronous equivalent of JUCE's button click in a peerless test.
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

kicklock::v2::ScopeFrame previewFrame()
{
    kicklock::v2::ScopeFrame f {};
    f.frameSeq = 10000;
    f.triggerLocked = f.sidechainPresent = true;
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
        f.kick[i] = float(kick);
        f.bassPre[i] = float(envelope * (std::sin(source - 0.91) + 0.17 * std::sin(2 * source)));
        f.bassPost[i] = float(duck * envelope * (std::sin(source + 0.43) + 0.14 * std::sin(2 * source)));
        f.sum[i] = f.kick[i] + f.bassPost[i];
        f.duckGain[i] = float(duck);
        peak = std::max(peak, std::abs(f.sum[i]));
        dryPeak = std::max(dryPeak, std::abs(f.bassPre[i] + f.kick[i]));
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
        lifecycle();
        controls();
        valueFormattingAndLayout();
        liveScope();
        screenshots();
    }
private:
    void lifecycle()
    {
        beginTest("Repeated open/close, six scales, advanced panel, and theme persistence");
        KickLockAudioProcessor p;
        p.prepareToPlay(48000, 256);
        for (int pass = 0; pass < 3; ++pass)
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
            juce::Component::SafePointer<juce::Component> scope = named(*editor, "Trigger-Locked Oscilloscope");
            expect(scope != nullptr && named(*editor, "Correction Mode") == nullptr);
            auto* scale = named<juce::ComboBox>(*editor, "UI Scale");
            auto* advanced = named(*editor, "Manual / Advanced Panel");
            expect(scale != nullptr && advanced != nullptr);
            if (!scale || !advanced) return;
            const float factors[] {0.8f, 0.9f, 1.f, 1.25f, 1.5f, 1.75f};
            for (int i = 0; i < 6; ++i)
            {
                scale->setSelectedId(i + 1, juce::sendNotificationSync);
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
            }
            expect(click(*editor, "Dark"));
            expectEquals(int(p.getLightTheme()), (pass + 1) % 2);
            editor.reset();
            expect(scope == nullptr, "No child survives editor destruction");
        }
        p.setNegativeVZoom(true);
        p.setShowGhost(false);
        p.setShowSum(true);
        juce::MemoryBlock state;
        p.getStateInformation(state);
        KickLockAudioProcessor restored;
        restored.setStateInformation(state.getData(), int(state.getSize()));
        expect(restored.getLightTheme() && restored.getUiScale() == 1.75f
            && restored.getNegativeVZoom() && !restored.getShowGhost() && restored.getShowSum());
    }

    void controls()
    {
        beginTest("APVTS segments, presets, compare and copy, marker gestures, undo/redo, bypass");
        KickLockAudioProcessor p;
        p.prepareToPlay(48000, 256);
        std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
        auto* factory = named<juce::ComboBox>(*editor, "Factory Preset");
        auto* scope = named<kicklock::ui::v2::ScopeView>(*editor, "Trigger-Locked Oscilloscope");
        expect(factory && scope);
        if (!factory || !scope) return;
        expectEquals(factory->getNumItems(), 8);
        expectEquals(factory->getText(), juce::String("Smart Auto"));
        expectEquals(get(p, "v2_smart_auto"), 1.f);
        expect(click(*editor, "Smart Auto", true));
        expectEquals(get(p, "v2_smart_auto"), 0.f);
        factory->setSelectedId(7, juce::sendNotificationSync);
        expectEquals(get(p, "v2_energy16"), 1.f);
        expect(click(*editor, "Energy 16", true));
        expectEquals(get(p, "v2_energy16"), 0.f);
        expectEquals(get(p, "v2_align_mode"), 0.f);
        expectEquals(get(p, "v2_latency_mode"), 0.f);
        expectEquals(get(p, "v2_rotation_mode"), 0.f);
        expectWithinAbsoluteError(get(p, "v2_threshold_db"), -15.f, 0.01f);
        expectWithinAbsoluteError(get(p, "v2_optimize_at_ms"), 70.f, 0.01f);
        expectWithinAbsoluteError(get(p, "v2_retrigger_ms"), 100.f, 0.01f);
        factory->setSelectedId(5, juce::sendNotificationSync);
        expectEquals(get(p, "v2_latency_mode"), 2.f);
        expect(click(*editor, "STUDIO 96ms"));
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
        beginTest("M4.1: value units, scale labels and aligned main dials");
        KickLockAudioProcessor p;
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
                       "Scale item fits without truncation: " + scale->getItemText(i) + " (text " + juce::String(width)
                       + " px, available " + juce::String(layout.getBorderSize().subtractedFrom(layout.getLocalBounds()).getWidth()) + " px)");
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
    }

    void liveScope()
    {
        beginTest("VBlank throttle, live processor TripleBuffer, and Freeze");
        KickLockAudioProcessor p;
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

        beginTest("Scope menu, persisted choice order, FFT capture and Freeze");
        auto* menu = named<juce::ComboBox>(editor, "Scope View");
        expect(menu && menu->getNumItems() == 5);
        if (!menu) return;
        const char* labels[] {"Triggered", "Free-run", "Phase Delta", "Separate", "Spectrum"};
        const int ids[] {0, 1, 2, 4, 3};
        for (int i = 0; i < 5; ++i)
        {
            menu->setSelectedItemIndex(i, juce::sendNotificationSync);
            expectEquals(menu->getText(), juce::String(labels[i]));
            expectEquals(get(p, "scopeViewMode"), float(ids[i]));
            expect(named(editor, "Ghost")->isVisible() == (i == 0));
            expect(scope->createComponentSnapshot(scope->getLocalBounds()).isValid());
        }
        auto* fft = named<SpectrumAnalyzer>(editor, "Spectrum Analyzer");
        expect(fft != nullptr);
        if (!fft) return;
        render(360 * 256);
        for (int i = 0; i < 100 && !fft->hasPublishedSpectrumForTesting(); ++i) juce::Thread::sleep(5);
        expect(fft->hasPublishedSpectrumForTesting());
        expect(click(editor, "Freeze", true) && !fft->isTimerRunning());
        expect(click(editor, "Freeze", true) && fft->isTimerRunning());
        set(p, "scopeViewMode", 4);
        expectEquals(menu->getText(), juce::String("Separate"));
        expect(named(editor, "Spectrum Analyzer") == nullptr);
        set(p, "scopeViewMode", 0);
        expect(named(editor, "Ghost")->isVisible());
        p.releaseResources();
    }

    void screenshots()
    {
        beginTest("Three reproducible native JUCE component snapshots");
        const auto requested = juce::SystemStats::getEnvironmentVariable("KICKLOCK_UI_PREVIEW_DIR", {});
        if (requested.isEmpty()) return; // CTest sets the destination; ordinary unit-test runs need not write files.
        const juce::File dir(requested);
        expect(dir.createDirectory().wasOk());
        KickLockAudioProcessor p;
        p.setShowGhost(true);
        p.setShowSum(true);
        p.setNegativeVZoom(true);
        set(p, "v2_duck_mode", 2);
        set(p, "v2_duck_amount", 58);
        set(p, "v2_sub_mono_enable", 1);
        KickLockAudioProcessorEditor editor(p);
        const auto frame = previewFrame();
        editor.displayScopeFrame(frame);
        const auto save = [&](const char* filename, int height)
        {
            auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.f);
            expectEquals(image.getWidth(), 920);
            expectEquals(image.getHeight(), height);
            expect(image.getPixelAt(58, 82) != image.getPixelAt(90, 225), "Snapshot is not blank");
            const auto file = dir.getChildFile(filename);
            juce::FileOutputStream output(file);
            expect(output.openedOk() && output.setPosition(0) && output.truncate().wasOk());
            expect(juce::PNGImageFormat().writeImageToStream(image, output));
            output.flush();
            expect(file.getSize() > 10000);
            logMessage("Preview: " + file.getFullPathName());
        };
        save("m4-dark-default.png", 580);
        expect(click(editor, "Dark"));
        save("m4-light-default.png", 580);
        expect(click(editor, "Dark"));
        expect(click(editor, "Manual / Advanced", true));
        save("m4-dark-advanced.png", 710);
    }
};

static GuiAcceptanceTests guiAcceptanceTests;
