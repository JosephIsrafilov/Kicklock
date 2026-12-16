#pragma once

#include <juce_core/juce_core.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iostream>
#include <thread>
#include <vector>

#include "PluginProcessor.h"

namespace
{
    constexpr double kSampleRate = 48000.0;
    constexpr double kTwoPi = juce::MathConstants<double>::twoPi;
}
