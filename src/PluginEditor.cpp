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
constexpr int logicalWidth = 920, defaultHeight = 580, advancedHeight = 710;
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
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, large ? 70 : 62, large ? 19 : 16);
        auto* parameter = state.getParameter(id);
        slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        addAndMakeVisible(slider);
        attachment = std::make_unique<APVTS::SliderAttachment>(state, id, slider);
        const std::string_view parameterId(id);
        if (parameterId == "v2_sub_taper_freq" || parameterId == "v2_duck_crossover")
            slider.textFromValueFunction = [](double value) { return juce::String(juce::roundToInt(value)); };
        if (unit.isNotEmpty()) slider.setTextValueSuffix(unit);
    }
    void resized() override
    {
        auto a = getLocalBounds();
        label.setBounds(a.removeFromTop(15));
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
          latency(p, "v2_latency_mode", "Latency", {"STUDIO 96ms", "SHORT 43ms", "LIVE 0ms"}),
          rotation(p, "v2_rotation_mode", "Rotation", {"FULL", "SUB-TAPER", "LIGHT"}),
          scope(p, look), telemetry(p, look), tooltip(this, 430)
    {
        setLookAndFeel(&look);
        setOpaque(true);
        setName("KickLock 2");
        for (auto* part : std::initializer_list<juce::Component*>{&align, &latency, &rotation, &scope, &telemetry, &preset, &scale})
            addAndMakeVisible(*part);
        for (auto* button : {&a, &b, &copy, &undo, &redo, &bypass, &theme, &advancedToggle})
        {
            button->setName(button->getButtonText());
            addAndMakeVisible(*button);
        }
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
            if (preset.getSelectedItemIndex() >= 0) processor.setCurrentProgram(preset.getSelectedItemIndex());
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
        attachChoice(*this, optimizeSync, "v2_optimize_at_sync", "Optimize Sync");
        attachChoice(*this, retriggerSync, "v2_retrigger_sync", "ReTrigger Sync");
        attachChoice(*this, duckMode, "v2_duck_mode", "Duck Mode");
        attachButton(*this, subMono, "v2_sub_mono_enable");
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
        attachButton(*this, smart, "v2_smart_auto");
        smart.setTooltip("Smart Auto: compare each kick with the dry bass and skip unnecessary turns");
        attachButton(*this, energy16, "v2_energy16");
        energy16.setTooltip("Studio / Per-Hit / Full: choose the strongest kick + bass sum from 16 phase angles");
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
            [this](float value) { advancedAuto.setVisible(value >= 1.5f); });
        autoVisibility->sendInitialUpdate();
        updateUtilities();
    }

    ~Surface() override { setLookAndFeel(nullptr); }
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
        scope.syncPreferences();
        const float wanted = processor.getUiScale();
        const auto nearest = std::min_element(scales.begin(), scales.end(), [wanted](float l, float r) {
            return std::abs(l - wanted) < std::abs(r - wanted);
        });
        const int scaleIndex = int(nearest - scales.begin());
        if (scale.getSelectedItemIndex() != scaleIndex)
            scale.setSelectedItemIndex(scaleIndex, juce::dontSendNotification);
        const int h = expanded ? advancedHeight : defaultHeight;
        if (getWidth() != logicalWidth || getHeight() != h || renderScale != *nearest)
        {
            renderScale = *nearest;
            setSize(logicalWidth, h);
            setTransform(juce::AffineTransform::scale(renderScale));
            editor.setSize(juce::roundToInt(logicalWidth * renderScale), juce::roundToInt(h * renderScale));
        }
    }
    void updateUtilities()
    {
        const auto value = [this](const char* id) { return processor.apvts.getRawParameterValue(id)->load(); };
        const bool perHit = value("v2_align_mode") == 0 && value("v2_latency_mode") == 0 && value("v2_rotation_mode") == 0;
        smart.setEnabled(perHit && value("v2_energy16") == 0);
        energy16.setEnabled(perHit);
        const auto current = processor.getActiveCompareSlot();
        if (a.getToggleState() != (current == 0))
            a.setToggleState(current == 0, juce::dontSendNotification);
        if (b.getToggleState() != (current == 1))
            b.setToggleState(current == 1, juce::dontSendNotification);
        const auto program = processor.getCurrentProgram();
        if (preset.getSelectedItemIndex() != program)
            preset.setSelectedItemIndex(program, juce::dontSendNotification);
    }
    void display(const kicklock::v2::ScopeFrame& frame)
    {
        scope.setFrame(frame);
        telemetry.setFrame(frame);
        if (advancedAuto.isEnabled() == frame.autoAlignOnceActive)
        {
            advancedAuto.setEnabled(!frame.autoAlignOnceActive);
            advancedAuto.setButtonText(frame.autoAlignOnceActive ? "Collecting 4 hits..." : "Auto Align Once");
        }
    }
    juce::Colour background() const { return look.colours().background; }

    void paint(juce::Graphics& g) override
    {
        const auto& p = look.colours();
        g.fillAll(p.background);
        panel(g, {12, 9, 896, 62}, p, 7);
        g.setColour(p.accent.withAlpha(0.16f));
        g.fillRoundedRectangle(24, 19, 30, 30, 7);
        g.setColour(p.accent);
        juce::Path mark;
        mark.startNewSubPath(29, 35);
        mark.lineTo(34, 35); mark.lineTo(38, 25); mark.lineTo(42, 42); mark.lineTo(46, 32); mark.lineTo(50, 32);
        g.strokePath(mark, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        text(g, "KickLock 2", {62, 15, 138, 27}, p.text, 23.5f, juce::Justification::centredLeft, true);
        text(g, "KICK / BASS PHASE ALIGNMENT", {24, 50, 176, 13}, p.muted, 9.4f, juce::Justification::centredLeft, true);
        text(g, "ALIGN", {213, 12, 168, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        text(g, "LATENCY", {394, 12, 237, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        text(g, "ROTATION", {644, 12, 253, 13}, p.muted, 9.f, juce::Justification::centredLeft, true);
        panel(g, {12, 459, 896, 109}, p, 7);
        g.setColour(p.border);
        for (int x : {150, 291, 432, 573, 714}) g.drawVerticalLine(x, 473, 554);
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

    void resized() override
    {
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
        scope.setBounds(12, 79, 896, 326);
        telemetry.setBounds(12, 410, 896, 44);
        for (size_t i = 0; i < mainDials.size(); ++i)
            mainDials[i]->setBounds(28 + int(i) * 141, 465, 106, 77);
        for (auto [component, column] : std::initializer_list<std::pair<juce::Component*, int>>{
                {&optimizeSync, 1}, {&retriggerSync, 2}, {&duckMode, 3}, {&subMono, 4}})
            component->setBounds(43 + column * 141, 544, 76, 19);
        smart.setBounds(724, 465, 92, 24);
        energy16.setBounds(820, 465, 79, 24);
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
    void updateStatus() { telemetry.updateStatus(); }
private:
    void selectSlot(int slot) { processor.selectCompareSlot(slot); updateUtilities(); }
    void setAdvanced(bool on)
    {
        expanded = on;
        advanced.setVisible(on);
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
    juce::ComboBox preset, scale, optimizeSync, retriggerSync, duckMode, stages, listen;
    juce::TextButton a {"A"}, b {"B"}, copy {"Copy"}, undo {"Undo"}, redo {"Redo"}, bypass {"Bypass"}, theme {"Dark"},
        smart {"Smart Auto"}, energy16 {"Energy 16"}, advancedToggle {"Manual / Advanced  v"}, subMono {"Sub Mono"}, polarity {"Polarity"}, phaseFilter {"Phase Filter"},
        crossover {"Crossover"}, peakGuard {"Peak Guard"}, advancedAuto {"Auto Align Once"};
    std::array<std::unique_ptr<Dial>, 5> mainDials;
    std::array<std::unique_ptr<Dial>, 8> moreDials;
    std::unique_ptr<APVTS::ButtonAttachment> bypassAttachment;
    std::vector<std::unique_ptr<APVTS::ComboBoxAttachment>> choiceAttachments;
    std::vector<std::unique_ptr<APVTS::ButtonAttachment>> buttonAttachments;
    std::unique_ptr<juce::ParameterAttachment> autoVisibility;
    juce::TooltipWindow tooltip;
    bool isLight = false, expanded = false;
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
    surface->refreshPreferences();
    surface->updateUtilities();
    surface->updateStatus();
    kicklock::v2::ScopeFrame frame {};
    if (processor.readScopeFrame(frame)) displayScopeFrame(frame);
    return true;
}
void KickLockAudioProcessorEditor::displayScopeFrame(const kicklock::v2::ScopeFrame& frame) { surface->display(frame); }
