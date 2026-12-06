#include "TestCommon.h"

#include "audio/AudioTestHarness.h"
#include "audio/AudioMetrics.h"
#include "audio/AudioSuiteHelpers.h"

#include <algorithm>
#include <cmath>
#include <future>
#include <vector>

class AudioStressTests : public juce::UnitTest
{
public:
    AudioStressTests() : juce::UnitTest ("AudioStress", "AudioStress") {}

    void runTest() override
    {
        sampleRateBlockSizeMatrix();
        variableBlockSizeSequence();
        hundredLoopWraps();
        concurrentInstances();
    }

private:
    // Release-stress limits. These are product contracts, declared here before
    // the matrix is executed; they are not adjusted from observed results.
    static constexpr float kMaximumOutputPeak = 6.0f;
    static constexpr double kMaximumTransitionScore = 5.0;
    static constexpr float kMaximumAbsoluteDc = 0.05f;
    static constexpr double kMinimumRealtimeFactor = 1.0;

    static bool hasSubnormalSample (const std::vector<float>& samples)
    {
        for (const auto sample : samples)
            if (std::fpclassify (sample) == FP_SUBNORMAL)
                return true;
        return false;
    }

    static float absoluteMean (const std::vector<float>& samples)
    {
        if (samples.empty())
            return 0.0f;

        double sum = 0.0;
        for (const auto sample : samples)
            sum += sample;
        return (float) std::abs (sum / (double) samples.size());
    }

    void assertReleaseStressContract (const RenderResult& render, const TransportPlan& plan, const juce::String& label)
    {
        expect (AudioMetrics::allFinite (render.output), label + ": finite output");
        expect (! hasSubnormalSample (render.output), label + ": no subnormal output samples");
        expectLessThan (AudioMetrics::peakAbs (render.output), kMaximumOutputPeak,
                        label + ": bounded output level");
        expectLessThan (absoluteMean (render.output), kMaximumAbsoluteDc,
                        label + ": no unexpected DC offset");
        expectLessThan (AudioSuite::worstBoundaryTransitionScore (render, plan), kMaximumTransitionScore,
                        label + ": crossfades stay click-safe");
        expectGreaterThan (render.realtimeFactor(), kMinimumRealtimeFactor,
                           label + ": processing remains faster than real time");
    }

    void sampleRateBlockSizeMatrix()
    {
        const double rates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };
        const int blockSizes[] = { 32, 64, 128, 256, 512, 1024, 2048 };

        for (const double rate : rates)
        {
            for (const int blockSize : blockSizes)
            {
                beginTest ("Stress: sr=" + juce::String (rate, 0) + " block=" + juce::String (blockSize));

                AudioHarnessConfig cfg;
                cfg.sampleRate = rate;
                cfg.blockSize = blockSize;

                AudioTestHarness harness (cfg);
                const auto fx = harness.resolveFixture ("repeatable_multi_note");
                expect (! fx.bass.empty(), "fixture resolves at this sample rate");
                if (fx.bass.empty())
                    continue;

                const auto plan = harness.planLinear (fx);
                const auto r = AudioSuite::render (harness, fx, plan);
                assertReleaseStressContract (r, plan, juce::String (fx.name));
                expectEquals (r.latency, (int) std::lround (rate * 0.096));
                expect (! r.frames.empty() && AudioSuite::lastHit (r.frames.back()) > 0);
                logMessage ("  realtime=" + juce::String (r.realtimeFactor(), 1) + "x");
            }
        }
    }

    void variableBlockSizeSequence()
    {
        beginTest ("Variable block sizes preserve the exact waveform and hit sequence");
        AudioHarnessConfig cfg;
        cfg.blockSizeSequence = { 32, 64, 128, 256, 512, 1024, 2048 };
        AudioTestHarness variable (cfg), fixed;
        const auto fx = fixed.resolveFixture ("repeatable_multi_note");
        const auto plan = variable.planLinear (fx);
        const auto a = AudioSuite::render (variable, fx, plan);
        const auto b = AudioSuite::render (fixed, fx, fixed.planLinear (fx));
        assertReleaseStressContract (a, plan, "variable block sizes");
        expect (a.output == b.output, "block partitioning adds no discontinuity");
        expect (! a.frames.empty() && ! b.frames.empty());
        if (! a.frames.empty() && ! b.frames.empty())
        {
            expectGreaterThan (AudioSuite::lastHit (a.frames.back()), 0);
            expectEquals (AudioSuite::lastHit (a.frames.back()), AudioSuite::lastHit (b.frames.back()));
            expectEquals (a.frames.back().thetaDeg, b.frames.back().thetaDeg);
        }
    }

    void hundredLoopWraps()
    {
        beginTest ("100 loop wraps preserve bounded output and hit telemetry");
        AudioTestHarness harness;
        const auto fx = harness.resolveFixture ("loop_wrap_first_kick");
        const auto plan = harness.planLoop (fx, 101);
        const auto r = AudioSuite::render (harness, fx, plan);
        assertReleaseStressContract (r, plan, "100 loop wraps");
        expect (! r.frames.empty());
        if (! r.frames.empty())
            expectGreaterThan (AudioSuite::lastHit (r.frames.back()), 100);
        expect (std::adjacent_find (r.frames.begin(), r.frames.end(), [] (const auto& a, const auto& b)
        {
            return a.frameSeq >= b.frameSeq;
        }) == r.frames.end(), "looping never rewinds frame publication");
    }

    void concurrentInstances()
    {
        beginTest ("Two concurrent instances with different rotations match their isolated renders");
        AudioTestHarness full;
        AudioHarnessConfig cfg;
        cfg.rotation = 2;
        AudioTestHarness light (cfg);
        const auto fx = full.resolveFixture ("repeatable_multi_note");
        const auto plan = full.planLinear (fx);
        auto first = std::async (std::launch::async, [&] { return AudioSuite::render (full, fx, plan); });
        auto second = std::async (std::launch::async, [&] { return AudioSuite::render (light, fx, plan); });
        const auto a = first.get(), b = second.get();
        assertReleaseStressContract (a, plan, "instance A");
        assertReleaseStressContract (b, plan, "instance B");
        expect (a.output != b.output, "test configurations produce different waveforms");
        expect (a.output == AudioSuite::render (full, fx, plan).output);
        expect (b.output == AudioSuite::render (light, fx, plan).output);
    }
};

static AudioStressTests audioStressTests;
