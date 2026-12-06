#include "TestCommon.h"
#include "audio/AudioSuiteHelpers.h"

class AudioSmokeTests final : public juce::UnitTest
{
public:
    AudioSmokeTests() : juce::UnitTest ("AudioSmoke", "AudioSmoke") {}

    void runTest() override
    {
        for (int latency : { 0, 2 })
        {
            AudioHarnessConfig cfg;
            cfg.latency = latency;
            AudioTestHarness harness (cfg);
            for (const auto* name : { "repeatable_multi_note", "same_note_phase_families" })
            {
                beginTest (juce::String (name) + (latency == 0 ? " STUDIO" : " LIVE"));
                const auto fx = harness.resolveFixture (name);
                expect (fx.totalSamples() > 0, "decoded fixture");
                const auto plan = harness.planLinear (fx);
                const auto first = AudioSuite::render (harness, fx, plan);
                const auto second = AudioSuite::render (harness, fx, plan);
                expectEquals (first.latency, latency == 0 ? 4608 : 0);
                expect (AudioMetrics::allFinite (first.output));
                expectLessThan (AudioMetrics::peakAbs (first.output), 4.0f);
                expectGreaterThan (AudioMetrics::peakAbs (first.output), 0.05f);
                expect (first.output == second.output, "fresh instances render bit-identically");
                expect (! first.frames.empty() && AudioSuite::lastHit (first.frames.back()) > 0,
                        "sidechain hits reach v2 telemetry");
                expectLessThan (AudioSuite::worstBoundaryTransitionScore (first, plan), 4.0);
            }
        }
    }
};

static AudioSmokeTests audioSmokeTests;
