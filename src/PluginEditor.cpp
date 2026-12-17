#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "ui/v2/KickLockV2LookAndFeel.h"
#include "ui/v2/ScopeView.h"
#include "ui/v2/TelemetryStrip.h"
#include "dsp/v2/DspMath.h"
#include <string_view>

namespace
{
using namespace kicklock::ui::v2;
using APVTS = juce::AudioProcessorValueTreeState;
constexpr int simpleWidth = 700, simpleHeight = 470;
constexpr int proWidth = 920, proHeight = 580, proAdvancedHeight = 710;
constexpr std::array scales {0.8f, 0.9f, 1.f, 1.25f, 1.5f, 1.75f};

class Segments final : public juce::Component
{
public:
    Segments(KickLockAudioProcessor& p, const char* id, const char* name, std::array<const char*, 3> labels)
        : attachment(*p.apvts.getParameter(id), [this](float v) {
            const auto selected = kicklock::v2::detail::choiceIndex(v, 2);
            for (int i = 0; i < 3; ++i) buttons[size_t(i)].setToggleState(i == selected, juce::dontSendNotification);
        }, &p.getUndoManager())
    {
        setName(name);
        for (int i = 0; i < 3; ++i)
        {
            auto& button = buttons[size_t(i)];
            button.setButtonText(labels[size_t(i)]);
            button.setName(labels[size_t(i)]);
            button.setTooltip(juce::String(name) + ": " + labels[size_t(i)]);
            button.onClick = [this, i] { attachment.setValueAsCompleteGesture(float(i)); };
            addAndMakeVisible(button);
        }
        attachment.sendInitialUpdate();
    }
    void setTooltipText(const juce::String& tip)
    {
        for (auto& button : buttons)
            button.setTooltip(button.getButtonText() + ": " + tip);
    }
    void resized() override
    {
        for (int i = 0; i < 3; ++i)
        {
            const int x = getWidth() * i / 3;
            buttons[size_t(i)].setBounds(x, 0, getWidth() * (i + 1) / 3 - x - (i == 2 ? 0 : 2), getHeight());
        }
    }
private:
    std::array<juce::TextButton, 3> buttons;
    juce::ParameterAttachment attachment;
};

void choices(juce::ComboBox& combo, APVTS& state, const char* id, const char* name)
{
    combo.setName(name);
    combo.setTooltip(name);
    if (const auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(state.getParameter(id)))
        combo.addItemList(parameter->choices, 1);
}

struct Dial final : juce::Component
{
    Dial(APVTS& state, const char* id, const char* name, juce::String unit, bool large)
    {
        setName(juce::String(name) + " Control");
        label.setText(name, juce::dontSendNotification);
        label.setFont(font(large ? 12.5f : 10.5f, true));
        label.setJustificationType(juce::Justification::centred);
        addAndMakeVisible(label);
        slider.setName(name);
        slider.setTooltip(juce::String(name) + " - double-click dial to reset; click the value to type");
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.24f, juce::MathConstants<float>::pi * 2.76f, true);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, large ? 72 : 62, large ? 19 : 16);
        auto* parameter = state.getParameter(id);
        slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        addAndMakeVisible(slider);
        attachment = std::make_unique<APVTS::SliderAttachment>(state, id, slider);
        const std::string_view parameterId(id);
        if (parameterId == "v2_sub_taper_freq" || parameterId == "v2_duck_crossover")
            slider.textFromValueFunction = [](double value) { return juce::String(juce::roundToInt(value)); };
        if (unit.isNotEmpty()) slider.setTextValueSuffix(unit);
    }
    void setTitleText(const juce::String& title, float fontSize)
    {
        label.setText(title, juce::dontSendNotification);
        label.setFont(font(fontSize, true));
    }
    void resized() override
    {
        auto a = getLocalBounds();
        label.setBounds(a.removeFromTop(16));
        slider.setBounds(a);
    }
    juce::Label label;
    juce::Slider slider;
    std::unique_ptr<APVTS::SliderAttachment> attachment;
};
}

class KickLockAudioProcessorEditor::Surface final : public juce::Component
{
public:
    Surface(KickLockAudioProcessorEditor& owner, KickLockAudioProcessor& p)
        : editor(owner), processor(p), align(p, "v2_align_mode", "Align", {"PER-HIT", "FOLLOW", "STATIC"}),
          latency(p, "v2_latency_mode", "Latency", {"STUDIO", "SHORT", "LIVE"}),
          rotation(p, "v2_rotation_mode", "Rotation", {"FULL", "SUB-TAPER", "LIGHT"}),
          scope(p, look), telemetry(p, look), tooltip(this, 430)
    {
        setLookAndFeel(&look);
        setOpaque(true);
        setName("KickLock 2");

        for (auto* part : std::initializer_list<juce::Component*>{&align, &latency, &rotation, &scope, &telemetry, &preset, &scale, &processingSummary})
            addAndMakeVisible(*part);
        for (auto* button : {&simpleBtn, &proBtn, &a, &b, &copy, &undo, &redo, &bypass, &theme, &advancedToggle})
        {
            button->setName(button->getButtonText());
            addAndMakeVisible(*button);
        }
        processingSummary.setName("Active processing modes");
        processingSummary.setJustificationType(juce::Justification::centredLeft);
        processingSummary.setFont(font(10.5f, true));
        simpleBtn.setTooltip("Minimal one-glance phase locking view");
        proBtn.setTooltip("Full studio view with modes, Clash Map, and expert controls");
        simpleBtn.onClick = [this] { setProView(false); };
        proBtn.onClick = [this] { setProView(true); };

        a.onClick = [this] { selectSlot(0); };
        b.onClick = [this] { selectSlot(1); };
        copy.onClick = [this] { processor.copyActiveCompareSlotToOther(); };
        copy.setTooltip("Copy all current parameters to the other comparison slot");
        undo.onClick = [this] { processor.undo(); updateUtilities(); };
        redo.onClick = [this] { processor.redo(); updateUtilities(); };
        bypass.setClickingTogglesState(true);
        bypassAttachment = std::make_unique<APVTS::ButtonAttachment>(p.apvts, "v2_bypass", bypass);
        theme.setTooltip("Switch dark / light appearance");
        theme.onClick = [this] { processor.setLightTheme(!processor.getLightTheme()); refreshPreferences(); };
        advancedToggle.setName("Manual / Advanced");
        advancedToggle.setClickingTogglesState(true);
        advancedToggle.onClick = [this] { setAdvanced(advancedToggle.getToggleState()); };

        preset.setName("Factory Preset");
        preset.setTooltip("KickLock 2 factory presets");
        for (int i = 0; i < p.getNumPrograms(); ++i) preset.addItem(p.getProgramName(i), i + 1);
        preset.onChange = [this] {
            if (preset.getSelectedItemIndex() >= 0)
                processor.setCurrentProgram(preset.getSelectedItemIndex());
            updateUtilities();
        };

        scale.setName("UI Scale");
        scale.setTooltip("Scale the editor without changing the project audio");
        for (size_t i = 0; i < scales.size(); ++i)
            scale.addItem(juce::String(juce::roundToInt(scales[i] * 100)) + "%", int(i) + 1);
        scale.onChange = [this] {
            if (const int i = scale.getSelectedItemIndex(); i >= 0)
            {
                processor.setUiScale(scales[size_t(i)]);
                refreshPreferences();
            }
        };

        addChildComponent(advanced);
        advanced.setName("Manual / Advanced Panel");
        constexpr const char* mainIds[] {"v2_threshold_db", "v2_optimize_at_ms", "v2_retrigger_ms", "v2_duck_amount", "v2_sub_mono_freq"};
        constexpr const char* mainNames[] {"Threshold", "Optimize At", "ReTrigger", "Duck Amount", "Sub Mono"};
        constexpr const char* mainUnits[] {" dB", " ms", " ms", " %", " Hz"};
        for (size_t i = 0; i < mainDials.size(); ++i)
        {
            mainDials[i] = std::make_unique<Dial>(p.apvts, mainIds[i], mainNames[i], mainUnits[i], true);
            addAndMakeVisible(*mainDials[i]);
        }

        mainDials[1]->slider.setTooltip("Set where the bass takes over from the kick. You can also drag the marker in the scope.");
        attachChoice(*this, optimizeSync, "v2_optimize_at_sync", "Optimize Sync");
        attachChoice(*this, retriggerSync, "v2_retrigger_sync", "ReTrigger Sync");
        attachChoice(*this, duckMode, "v2_duck_mode", "Duck Mode");
        attachButton(*this, autoDuck, "v2_duck_auto");
        autoDuck.setTooltip("Use Low-Only when Duck Amount is raised and Mode is Off. "
                            "Explicit Full or Low-Only takes priority; disable Auto for explicit Off.");
        attachButton(*this, subMono, "v2_sub_mono_enable");
        simplePeakGuard.setName("Simple Peak Guard");
        const auto guardHint = "Softens monitored kick + bass sample peaks by reducing bass only. "
                               "Does not limit the kick or guarantee true-peak headroom.";
        simplePeakGuard.setTooltip(guardHint);
        peakGuard.setTooltip(guardHint);
        latency.setTooltipText("PDC changes apply with transport stopped. Live reports zero processing delay. "
                               "Per-Hit estimates roughly 14–30 ms after onset; Follow tracks overlap and updates when confident.");
        attachButton(*this, simplePeakGuard, "v2_peak_guard");

        constexpr const char* advancedIds[] {"v2_manual_phase_deg", "delay_ms", "allpass_freq", "rotatorQ",
            "crossover_freq", "v2_sub_taper_freq", "v2_duck_crossover", "v2_duck_release_ms"};
        constexpr const char* advancedNames[] {"Manual Phase", "Delay", "Filter Freq", "Filter Q",
            "Crossover Freq", "Sub-Taper Freq", "Duck Crossover", "Duck Release"};
        const juce::String advancedUnits[] {juce::String::fromUTF8("°"), {}, {}, {}, {}, " Hz", " Hz", " ms"};
        for (size_t i = 0; i < moreDials.size(); ++i)
        {
            moreDials[i] = std::make_unique<Dial>(p.apvts, advancedIds[i], advancedNames[i], advancedUnits[i], false);
            advanced.addAndMakeVisible(*moreDials[i]);
        }
        moreDials[1]->slider.setTooltip("Positive values delay the bass. Negative values advance it only within available lookahead: "
                                       "Live cannot advance, Short advances only with Sub-Taper, and Studio Sub-Taper uses reduced headroom.");
        attachButton(advanced, polarity, "polarity_invert");
        attachButton(advanced, phaseFilter, "allpass_enable");
        attachButton(advanced, crossover, "crossover_enable");
        attachButton(advanced, peakGuard, "v2_peak_guard");
        attachChoice(advanced, stages, "rotatorStages", "Filter Stages");
        attachChoice(advanced, listen, "v2_listen_mode", "Listen");
        advancedAuto.setName("Advanced Auto Align Once");
        advancedAuto.onClick = [this] { processor.triggerAutoAlignOnce(); };
        advanced.addChildComponent(advancedAuto);
        autoVisibility = std::make_unique<juce::ParameterAttachment>(*p.apvts.getParameter("v2_align_mode"),
            [this](float value) { advancedAuto.setVisible(value >= 1.5f); updateControlStates(); });
        autoVisibility->sendInitialUpdate();

        applyViewVisibility();
        updateUtilities();
        updateControlStates();
    }

    ~Surface() override { setLookAndFeel(nullptr); }

    void setProView(bool nextPro)
    {
        processor.setProView(nextPro);
        refreshPreferences();
    }

    void applyViewVisibility()
    {
        simpleBtn.setToggleState(!isPro, juce::dontSendNotification);
        proBtn.setToggleState(isPro, juce::dontSendNotification);
        scope.setCompactMode(!isPro);

        for (auto* widget : std::initializer_list<juce::Component*>{
                &align, &latency, &rotation, &a, &b, &copy, &undo, &redo, &telemetry,
                &optimizeSync, &retriggerSync, &duckMode, &subMono, &advancedToggle, mainDials[4].get()})
            widget->setVisible(isPro);

        simplePeakGuard.setVisible(!isPro);
        autoDuck.setVisible(true);
        advanced.setVisible(isPro && expanded);
        mainDials[3]->setTitleText(isPro ? "Duck Amount" : "Duck", 12.5f);
        for (int i = 0; i < 4; ++i)
            mainDials[size_t(i)]->setVisible(true);
    }

    void refreshPreferences()
    {
        const bool light = processor.getLightTheme();
        if (light != isLight)
        {
            isLight = light;
            look.setLight(light);
            theme.setButtonText(light ? "Light" : "Dark");
            sendLookAndFeelChange();
            repaint();
        }
        const bool wantPro = processor.getProView();
        const bool viewChanged = (wantPro != isPro);
        if (viewChanged)
        {
            isPro = wantPro;
            applyViewVisibility();
        }
        scope.syncPreferences();
        const float wanted = processor.getUiScale();
        const auto nearest = std::min_element(scales.begin(), scales.end(), [wanted](float l, float r) {
            return std::abs(l - wanted) < std::abs(r - wanted);
        });
        const int scaleIndex = int(nearest - scales.begin());
        if (scale.getSelectedItemIndex() != scaleIndex)
            scale.setSelectedItemIndex(scaleIndex, juce::dontSendNotification);

        const int w = isPro ? proWidth : simpleWidth;
        const int h = isPro ? (expanded ? proAdvancedHeight : proHeight) : simpleHeight;
        if (getWidth() != w || getHeight() != h || std::abs(renderScale - *nearest) > 1.0e-5f || viewChanged)
        {
            renderScale = *nearest;
            setSize(w, h);
            resized();
            setTransform(juce::AffineTransform::scale(renderScale));
            editor.setSize(juce::roundToInt(w * renderScale), juce::roundToInt(h * renderScale));
            repaint();
        }
    }

    void updateUtilities()
    {
        const auto current = processor.getActiveCompareSlot();
        if (a.getToggleState() != (current == 0))
            a.setToggleState(current == 0, juce::dontSendNotification);
        if (b.getToggleState() != (current == 1))
            b.setToggleState(current == 1, juce::dontSendNotification);
        const auto program = processor.getCurrentProgram();
        if (preset.getSelectedItemIndex() != program)
            preset.setSelectedItemIndex(program, juce::dontSendNotification);
        updateControlStates();
    }

    void updateControlStates()
    {
        const auto raw = [this](const char* id) {
            return processor.apvts.getRawParameterValue(id)->load(std::memory_order_relaxed);
        };
        const int alignIdx = kicklock::v2::detail::choiceIndex(raw("v2_align_mode"), 2);
        const int rotIdx = kicklock::v2::detail::choiceIndex(raw("v2_rotation_mode"), 2);
        const int duckIdx = kicklock::v2::detail::choiceIndex(raw("v2_duck_mode"), 2);
        const bool autoDucking = raw("v2_duck_auto") > 0.5f && duckIdx == 0;
        const bool monoOn = raw("v2_sub_mono_enable") > 0.5f;
        const bool apOn = raw("allpass_enable") > 0.5f;
        const bool xoverOn = raw("crossover_enable") > 0.5f;
        const bool triggerActive = (alignIdx != 2) || lastAutoAlignActive;
        constexpr float dim = 0.42f;

        mainDials[0]->setAlpha(triggerActive ? 1.0f : dim);
        mainDials[1]->setAlpha(triggerActive ? 1.0f : dim);
        mainDials[2]->setAlpha(triggerActive ? 1.0f : dim);
        optimizeSync.setAlpha(triggerActive ? 1.0f : dim);
        retriggerSync.setAlpha(triggerActive ? 1.0f : dim);

        mainDials[3]->setAlpha((duckIdx != 0 || autoDucking) ? 1.0f : dim);
        mainDials[4]->setAlpha(monoOn ? 1.0f : dim);

        moreDials[2]->setAlpha(apOn ? 1.0f : dim);     // Filter Freq
        moreDials[3]->setAlpha(apOn ? 1.0f : dim);     // Filter Q
        stages.setAlpha(apOn ? 1.0f : dim);
        moreDials[4]->setAlpha(xoverOn ? 1.0f : dim);  // Crossover Freq
        moreDials[5]->setAlpha(rotIdx == 1 ? 1.0f : dim); // Sub-Taper Freq
        moreDials[6]->setAlpha((duckIdx == 2 || autoDucking) ? 1.0f : dim); // Duck Crossover
        moreDials[7]->setAlpha((duckIdx != 0 || autoDucking) ? 1.0f : dim); // Duck Release

        const int activeLatency = lastLatencyMode >= 0 ? lastLatencyMode
            : kicklock::v2::detail::choiceIndex(raw("v2_latency_mode"), 2);
        constexpr std::array alignNames {"Per-Hit", "Follow", "Static"};
        constexpr std::array latencyNames {"Studio", "Short", "Live"};
        constexpr std::array rotationNames {"Full", "Sub-Taper", "Light"};
        constexpr std::array duckNames {"Off", "Full", "Low-Only"};
        const bool pending = processor.isLatencyChangePending();
        const double sampleRate = processor.getSampleRate();
        const int pdc = lastLatencyMode >= 0 ? lastLatencySamples : processor.getV2LatencySamples();
        const auto latencyLabel = sampleRate > 0.0 ? juce::String(latencyNames[size_t(activeLatency)]) + " "
            + juce::String(pdc * 1000.0 / sampleRate, pdc == 0 ? 0 : 1) + " ms PDC"
            : juce::String(latencyNames[size_t(activeLatency)]);
        juce::String status = juce::String(alignNames[size_t(alignIdx)]) + "  /  " + latencyLabel
            + "  /  " + rotationNames[size_t(rotIdx)] + "  /  Duck "
            + (autoDucking ? (raw("v2_duck_amount") > 0.f ? "Auto (Low-Only)" : "Auto") : duckNames[size_t(duckIdx)]);
        if (pending)
        {
            const char* pendingHint = !processor.isTransportStateKnown() ? "Reload plug-in to apply latency"
                : processor.isTransportPlaying() ? "Stop transport to apply latency" : "Latency applies on next audio block";
            status += juce::String("  /  ") + pendingHint;
        }
        const char* liveHint = activeLatency != 2 ? "" : alignIdx == 0 ? "Per-Hit estimates roughly 14–30 ms after onset"
            : alignIdx == 1 ? "Follow tracks overlap and updates when confident" : "";
        const auto proStatus = pending ? status
            : *liveHint != '\0' ? latencyLabel + "  /  " + liveHint : latencyLabel;
        if (!pending && *liveHint != '\0') status += juce::String("  /  ") + liveHint;
        const auto nextSummary = isPro ? proStatus : status;
        if (processingSummary.getText() != nextSummary)
        {
            processingSummary.setText(nextSummary, juce::dontSendNotification);
            processingSummary.setTooltip(nextSummary);
        }

        moreDials[0]->slider.setTooltip(alignIdx == 2
            ? "Main manual phase rotation angle"
            : "Phase trim offset added on top of automatic alignment");
    }

    void display(const kicklock::v2::ScopeFrame& frame)
    {
        if (!triggerSeeded)
        {
            lastTriggerSeq = frame.triggerSeq;
            triggerSeeded = true;
        }
        else if (frame.triggerSeq != lastTriggerSeq)
        {
            lastTriggerSeq = frame.triggerSeq;
            triggerPulse = 1.0f;
        }
        lastAutoAlignActive = frame.autoAlignOnceActive;
        lastLatencyMode = std::clamp(frame.latencyMode, 0, 2);
        lastLatencySamples = frame.latencySamples;
        scope.setTriggerPulse(triggerPulse);
        scope.setFrame(frame);
        telemetry.setFrame(frame);
        if (advancedAuto.isEnabled() == frame.autoAlignOnceActive)
        {
            advancedAuto.setEnabled(!frame.autoAlignOnceActive);
            advancedAuto.setButtonText(frame.autoAlignOnceActive ? "Collecting 4 hits..." : "Auto Align Once");
        }
        updateControlStates();
    }

    void tickPulse()
    {
        if (triggerPulse > 0.0f)
        {
            triggerPulse = std::max(0.0f, triggerPulse - 0.08f);
            scope.setTriggerPulse(triggerPulse);
            if (!isPro)
                repaint(18, 344, 155, 30);
            scope.repaint();
        }
    }

    juce::Colour background() const { return look.colours().background; }

    void paint(juce::Graphics& g) override
    {
        const auto& p = look.colours();
        g.fillAll(p.background);
        if (!isPro)
        {
            panel(g, {12, 10, 676, 48}, p, 8);
            g.setColour(p.accent.withAlpha(0.16f));
            g.fillRoundedRectangle(22, 20, 28, 28, 7);
            g.setColour(p.accent);
            juce::Path mark;
            mark.startNewSubPath(26, 35);
            mark.lineTo(31, 35); mark.lineTo(34, 26); mark.lineTo(38, 41); mark.lineTo(42, 32); mark.lineTo(46, 32);
            g.strokePath(mark, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            text(g, "KickLock 2", {56, 15, 114, 24}, p.text, 20.5f, juce::Justification::centredLeft, true);
            text(g, "PHASE LOCK", {57, 38, 100, 12}, p.muted, 8.8f, juce::Justification::centredLeft, true);

            panel(g, {12, 342, 676, 116}, p, 8);
            g.setColour(p.border);
            for (int x : {181, 350, 519}) g.drawVerticalLine(x, 356, 444);
            return;
        }

        panel(g, {12, 9, 896, 62}, p, 7);
        g.setColour(p.accent.withAlpha(0.16f));
        g.fillRoundedRectangle(24, 15, 28, 28, 7);
        g.setColour(p.accent);
        juce::Path mark;
        mark.startNewSubPath(28, 30);
        mark.lineTo(33, 30); mark.lineTo(36, 21); mark.lineTo(40, 36); mark.lineTo(44, 27); mark.lineTo(48, 27);
        g.strokePath(mark, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        text(g, "KickLock 2", {59, 13, 140, 26}, p.text, 22.f, juce::Justification::centredLeft, true);
        text(g, "ALIGN", {213, 12, 168, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        text(g, "LATENCY", {394, 12, 237, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        text(g, "ROTATION", {644, 12, 253, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        panel(g, {12, 459, 896, 109}, p, 7);
        g.setColour(p.border);
        for (int x : {150, 291, 432, 573, 714}) g.drawVerticalLine(x, 473, 554);
        text(g, "EXPERT CONTROLS", {735, 476, 156, 16}, p.muted, 10.5f, juce::Justification::centredLeft, true);
        text(g, "Manual timing and filters", {735, 525, 167, 18}, p.muted, 10.5f);
        if (expanded)
        {
            panel(g, {12, 576, 896, 122}, p, 7);
            g.setColour(p.border);
            g.drawHorizontalLine(653, 27, 893);
            text(g, "STAGES", {318, 660, 78, 15}, p.muted, 9.f, juce::Justification::centredLeft, true);
            text(g, "MONITOR", {625, 660, 71, 15}, p.muted, 9.f, juce::Justification::centredLeft, true);
        }
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        if (isPro)
            return;
        const auto& p = look.colours();
        const bool active = triggerPulse > 0.05f;
        const auto colour = active ? p.good.interpolatedWith(p.accent, triggerPulse * 0.5f) : p.muted.withAlpha(0.35f);
        if (active)
        {
            g.setColour(colour.withAlpha(0.28f * triggerPulse));
            g.fillEllipse(127.f, 354.f, 14.f, 14.f);
        }
        g.setColour(colour);
        g.fillEllipse(130.f, 357.f, 8.f, 8.f);
    }

    void resized() override
    {
        if (!isPro)
        {
            simpleBtn.setBounds(178, 22, 58, 24);
            proBtn.setBounds(238, 22, 58, 24);
            preset.setBounds(312, 23, 148, 22);
            bypass.setBounds(466, 23, 68, 22);
            theme.setBounds(540, 23, 58, 22);
            scale.setBounds(604, 23, 74, 22);
            processingSummary.setBounds(25, 57, 650, 17);
            scope.setBounds(12, 75, 676, 259);
            for (int i = 0; i < 3; ++i)
                mainDials[size_t(i)]->setBounds(28 + i * 169, 353, 134, 92);
            mainDials[3]->setBounds(535, 349, 134, 82);
            autoDuck.setBounds(534, 433, 47, 19);
            simplePeakGuard.setBounds(585, 433, 93, 19);
            return;
        }

        simpleBtn.setBounds(24, 47, 85, 20);
        proBtn.setBounds(111, 47, 85, 20);
        align.setBounds(213, 25, 168, 19);
        latency.setBounds(394, 25, 237, 19);
        rotation.setBounds(644, 25, 252, 19);
        int x = 213;
        for (auto [widget, w] : std::initializer_list<std::pair<juce::Component*, int>>{
                {&preset, 153}, {&a, 27}, {&b, 27}, {&copy, 45}, {&undo, 51}, {&redo, 51}, {&bypass, 67}, {&theme, 61}, {&scale, 75}})
        {
            widget->setBounds(x, 47, w, 20);
            x += w + 5;
        }
        processingSummary.setBounds(25, 70, 865, 14);
        scope.setBounds(12, 86, 896, 319);
        telemetry.setBounds(12, 410, 896, 44);
        for (size_t i = 0; i < mainDials.size(); ++i)
            mainDials[i]->setBounds(28 + int(i) * 141, 465, 106, 77);
        for (auto [component, column] : std::initializer_list<std::pair<juce::Component*, int>>{
                {&optimizeSync, 1}, {&retriggerSync, 2}, {&subMono, 4}})
            component->setBounds(43 + column * 141, 544, 76, 19);
        duckMode.setBounds(443, 544, 76, 19);
        autoDuck.setBounds(523, 544, 41, 19);
        advancedToggle.setBounds(734, 496, 154, 26);
        advanced.setBounds(12, 576, 896, 122);
        for (size_t i = 0; i < moreDials.size(); ++i)
            moreDials[i]->setBounds(11 + int(i) * 110, 6, 103, 70);
        polarity.setBounds(15, 86, 83, 23);
        phaseFilter.setBounds(106, 86, 101, 23);
        crossover.setBounds(215, 86, 84, 23);
        stages.setBounds(382, 86, 66, 23);
        peakGuard.setBounds(474, 86, 100, 23);
        listen.setBounds(676, 86, 68, 23);
        advancedAuto.setBounds(750, 86, 132, 23);
    }

    void updateStatus() { telemetry.updateStatus(); scope.updateSpectrum(); }
private:
    void selectSlot(int slot)
    {
        processor.selectCompareSlot(slot);
        updateUtilities();
    }
    void setAdvanced(bool on)
    {
        expanded = on;
        advanced.setVisible(isPro && on);
        advancedToggle.setButtonText(on ? "Manual / Advanced  ^" : "Manual / Advanced  v");
        refreshPreferences();
    }
    void attachChoice(juce::Component& parent, juce::ComboBox& combo, const char* id, const char* title)
    {
        choices(combo, processor.apvts, id, title);
        parent.addAndMakeVisible(combo);
        choiceAttachments.push_back(std::make_unique<APVTS::ComboBoxAttachment>(processor.apvts, id, combo));
    }
    void attachButton(juce::Component& parent, juce::TextButton& button, const char* id)
    {
        if (button.getName().isEmpty())
            button.setName(button.getButtonText());
        button.setClickingTogglesState(true);
        parent.addAndMakeVisible(button);
        buttonAttachments.push_back(std::make_unique<APVTS::ButtonAttachment>(processor.apvts, id, button));
    }
    KickLockAudioProcessorEditor& editor;
    KickLockAudioProcessor& processor;
    KickLockV2LookAndFeel look;
    Segments align, latency, rotation;
    ScopeView scope;
    TelemetryStrip telemetry;
    juce::Component advanced;
    juce::Label processingSummary;
    juce::ComboBox preset, scale, optimizeSync, retriggerSync, duckMode, stages, listen;
    juce::TextButton simpleBtn {"SIMPLE"}, proBtn {"PRO"}, a {"A"}, b {"B"}, copy {"Copy"}, undo {"Undo"}, redo {"Redo"},
        bypass {"Bypass"}, theme {"Dark"}, advancedToggle {"Manual / Advanced  v"}, simplePeakGuard {"Sample Guard"},
        autoDuck {"Auto"}, subMono {"Sub Mono"}, polarity {"Polarity"}, phaseFilter {"Phase Filter"}, crossover {"Crossover"},
        peakGuard {"Sample Guard"}, advancedAuto {"Auto Align Once"};
    std::array<std::unique_ptr<Dial>, 5> mainDials;
    std::array<std::unique_ptr<Dial>, 8> moreDials;
    std::unique_ptr<APVTS::ButtonAttachment> bypassAttachment;
    std::vector<std::unique_ptr<APVTS::ComboBoxAttachment>> choiceAttachments;
    std::vector<std::unique_ptr<APVTS::ButtonAttachment>> buttonAttachments;
    std::unique_ptr<juce::ParameterAttachment> autoVisibility;
    juce::TooltipWindow tooltip;
    bool isLight = false, isPro = false, expanded = false, triggerSeeded = false;
    bool lastAutoAlignActive = false;
    int lastLatencyMode = -1, lastLatencySamples = 0;
    std::uint32_t lastTriggerSeq = 0;
    float triggerPulse = 0.0f;
    float renderScale = 0;
};

KickLockAudioProcessorEditor::KickLockAudioProcessorEditor(KickLockAudioProcessor& p)
    : AudioProcessorEditor(p), processor(p), surface(std::make_unique<Surface>(*this, p)),
      vblank(this, [this](double time) { updateTelemetry(time); })
{
    setOpaque(true);
    setResizable(false, false);
    addAndMakeVisible(*surface);
    surface->refreshPreferences();
    updateTelemetry(0);
}
KickLockAudioProcessorEditor::~KickLockAudioProcessorEditor() = default;
void KickLockAudioProcessorEditor::resized() { if (surface) surface->setTopLeftPosition(0, 0); }
void KickLockAudioProcessorEditor::paint(juce::Graphics& g) { g.fillAll(surface->background()); }

void KickLockAudioProcessorEditor::parentHierarchyChanged()
{
#if JUCE_WINDOWS
    if (auto* peer = getPeer())
    {
        const auto available = peer->getAvailableRenderingEngines();
        const int direct2D = available.indexOf("Direct2D");
        if (direct2D >= 0 && peer->getCurrentRenderingEngine() != direct2D)
            peer->setCurrentRenderingEngine(direct2D);
    }
#endif
}

bool KickLockAudioProcessorEditor::updateTelemetry(double time)
{
    if (lastUpdate >= 0 && time >= lastUpdate && time - lastUpdate < (1.0 / 60.0 - 1e-9)) return false;
    lastUpdate = time;
    surface->tickPulse();
    surface->refreshPreferences();
    surface->updateUtilities();
    surface->updateStatus();
    kicklock::v2::ScopeFrame frame {};
    // A rolling update can overtake the final capture between two timer ticks.
    if (processor.readCompletedScope(frame)) displayScopeFrame(frame);
    if (processor.readScopeFrame(frame)) displayScopeFrame(frame);
    return true;
}
void KickLockAudioProcessorEditor::displayScopeFrame(const kicklock::v2::ScopeFrame& frame) { surface->display(frame); }
