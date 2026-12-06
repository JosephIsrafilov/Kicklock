#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "dsp/v2/ScopeFrame.h"
#include "TestPlayHead.h"
#include "AudioFixtureGenerators.h"

#include <string>
#include <vector>

struct AudioHarnessConfig
{
    double sampleRate = 48000.0;
    int blockSize = 512;
    std::vector<int> blockSizeSequence;
    bool requireRealOverride = false;
    int align = 0, latency = 0, rotation = 0;  // PER-HIT / STUDIO / FULL
};

struct ResolvedFixture
{
    std::string name;
    bool fromRealOverride = false;
    double sampleRate = 48000.0, bpm = 120.0;
    std::vector<float> bass, kick;
    std::vector<GeneratedAudioFixture::Event> events;
    int loopStartSample = 0, loopEndSample = 0;
    juce::File bassWav, kickWav;

    int totalSamples() const { return (int) std::min (bass.size(), kick.size()); }
    int effectiveLoopEnd() const { return loopEndSample > 0 ? loopEndSample : totalSamples(); }
};

struct RenderResult
{
    std::vector<float> output, dryBassReference;
    std::vector<kicklock::v2::ScopeFrame> frames;
    int latency = 0;
    double processedSeconds = 0.0, wallSeconds = 0.0;
    double realtimeFactor() const { return wallSeconds > 0.0 ? processedSeconds / wallSeconds : 0.0; }
};

// Drive the real v2 processor with decoded stems and scripted host transport.
class AudioTestHarness
{
public:
    explicit AudioTestHarness (AudioHarnessConfig cfgIn = {}) : cfg (std::move (cfgIn)) {}

    static juce::File fixturesDir();
    static juce::File realOverrideDir();
    ResolvedFixture resolveFixture (const std::string& name);
    TransportPlan planLinear (const ResolvedFixture& fx);
    TransportPlan planLoop (const ResolvedFixture& fx, int iterations);
    TransportPlan planWithSeek (const ResolvedFixture& fx, double seekAtFraction);
    TransportPlan planWithStopStart (const ResolvedFixture& fx, double stopAtFraction, int silentBlocks);
    RenderResult render (KickLockAudioProcessor&, const ResolvedFixture&, const TransportPlan&);
    void prepareProcessor (KickLockAudioProcessor&) const;

    static void setParameter (KickLockAudioProcessor& processor, const char* id, float value)
    {
        auto* parameter = processor.apvts.getParameter (id);
        jassert (parameter != nullptr);
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
    }

private:
    int nextBlockSize (int blockIndex) const;
    AudioHarnessConfig cfg;
};
