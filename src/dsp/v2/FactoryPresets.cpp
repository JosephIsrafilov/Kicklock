#include "FactoryPresets.h"

namespace kicklock::v2
{
const std::array<const char*, ParamCount> parameterIds {
    "v2_align_mode", "v2_latency_mode", "v2_rotation_mode", "v2_threshold_db",
    "v2_optimize_at_ms", "v2_optimize_at_sync", "v2_retrigger_ms", "v2_retrigger_sync",
    "v2_manual_phase_deg", "v2_sub_taper_freq", "v2_duck_mode", "v2_duck_amount",
    "v2_duck_crossover", "v2_duck_release_ms", "v2_sub_mono_enable", "v2_sub_mono_freq",
    "v2_peak_guard", "v2_listen_mode", "v2_bypass", "v2_energy16", "v2_smart_auto"
};
const ParameterValues parameterDefaults {0, 0, 0, -24, 36, 0, 120, 0, 0, 120, 0, 0, 140, 90, 0, 100, 0, 0, 0, 0, 1};

void addParameters(juce::AudioProcessorValueTreeState::ParameterLayout& layout)
{
    const auto id = [](Param p) { return juce::ParameterID{parameterIds[p], 2}; };
    const auto choice = [&](Param p, const char* name, const juce::StringArray& choices)
    {
        layout.add(std::make_unique<juce::AudioParameterChoice>(id(p), name, choices, 0));
    };
    const auto number = [&](Param p, const char* name, float low, float high, float step, float skew = 1)
    {
        layout.add(std::make_unique<juce::AudioParameterFloat>(id(p), name,
            juce::NormalisableRange<float>{low, high, step, skew}, parameterDefaults[p]));
    };
    const auto toggle = [&](Param p, const char* name)
    {
        layout.add(std::make_unique<juce::AudioParameterBool>(id(p), name, parameterDefaults[p] > 0.5f));
    };
    const juce::StringArray sync {"Ms", "1/32", "1/16", "1/16d", "1/16t", "1/8", "1/8d", "1/8t", "1/4", "1/2"};
    choice(Align, "Align Mode", {"Per-Hit", "Follow", "Static"});
    choice(Latency, "Latency Mode", {"Studio", "Short", "Live"});
    choice(Rotation, "Rotation Mode", {"Full", "Sub-Taper", "Light"});
    number(Threshold, "Onset Threshold", -48, 0, 0.1f);
    number(Optimize, "Optimize At", 0, 80, 0.1f);
    choice(OptimizeSync, "Optimize At Sync", sync);
    number(Retrigger, "Retrigger", 20, 1000, 1);
    choice(RetriggerSync, "Retrigger Sync", sync);
    number(Phase, "Manual Phase", -180, 180, 0.1f);
    number(Taper, "Sub-Taper Frequency", 60, 400, 0, 0.5f);
    choice(Duck, "Duck Mode", {"Off", "Full", "Low-Only"});
    number(Amount, "Duck Amount", 0, 100, 0.1f);
    number(DuckFrequency, "Duck Crossover", 80, 300, 0, 0.5f);
    number(Release, "Duck Release", 20, 300, 1);
    toggle(Mono, "Sub Mono");
    number(MonoFrequency, "Sub Mono Frequency", 60, 160, 1);
    toggle(Guard, "Peak Guard");
    choice(Listen, "Listen", {"Bass", "Sum", "Kick", "Delta"});
    toggle(Bypass, "Bypass");
    toggle(Energy16, "Energy 16");
    toggle(SmartAuto, "Smart Auto");
}

const std::array<FactoryPreset, 8> factoryPresets {{
    {"EDM Tight",             {0, 0, 0, -24,  36, 0, 120, 0, 0, 120, 2, 28, 140,  90, 1, 100, 1, 0, 0}},
    {"Psytrance Rolling",      {0, 1, 0, -25,  16, 0,  90, 0, 0, 120, 2, 18, 130,  55, 1, 110, 0, 0, 0}},
    {"Trap 808 Glide",        {0, 0, 1, -26,  30, 0, 175, 0, 0, 130, 1, 20, 150, 120, 0, 100, 1, 0, 0}},
    {"Techno Rumble",         {1, 0, 1, -28,  38, 0, 145, 0, 0, 150, 2, 36, 160, 125, 1, 120, 1, 0, 0}},
    {"Live Zero-Latency",     {0, 2, 0, -24,  36, 0, 120, 0, 0, 120, 0,  0, 140,  90, 0, 100, 0, 0, 0}},
    {"Neutral",               {2, 2, 2, -24,  36, 0, 120, 0, 0, 120, 0,  0, 140,  90, 0, 100, 0, 0, 0}},
    {"Per-Hit 70 ms",         {0, 0, 0, -15,  70, 0, 100, 0, 0, 120, 0,  0, 140,  90, 0, 100, 0, 0, 0, 1}},
    {"Smart Auto", parameterDefaults}
}};
}
