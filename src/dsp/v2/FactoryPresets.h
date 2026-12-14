#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

namespace kicklock::v2
{
enum Param : std::size_t
{
    Align, Latency, Rotation, Threshold, Optimize, OptimizeSync, Retrigger, RetriggerSync,
    Phase, Taper, Duck, Amount, DuckFrequency, Release, Mono, MonoFrequency, Guard,
    Listen, Bypass, Energy16, SmartAuto, ParamCount
};
using ParameterValues = std::array<float, ParamCount>;
extern const std::array<const char*, ParamCount> parameterIds;
extern const ParameterValues parameterDefaults;
void addParameters(juce::AudioProcessorValueTreeState::ParameterLayout& layout);

struct FactoryPreset { const char* name; ParameterValues values; };
extern const std::array<FactoryPreset, 8> factoryPresets;
}
