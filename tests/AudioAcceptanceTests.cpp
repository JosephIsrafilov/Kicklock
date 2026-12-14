#include "TestCommon.h"
#include "audio/AudioSuiteHelpers.h"

class AudioAcceptanceTests final : public juce::UnitTest
{
public:
    AudioAcceptanceTests() : juce::UnitTest ("AudioAcceptance", "AudioAcceptance") {}

    void runTest() override
    {
        const char* names[] { "repeatable_multi_note", "same_note_phase_families", "free_running_phase",
            "distorted_bass", "glide", "unison_modulated", "weak_or_missing_kick", "rapid_transitions",
            "loop_wrap_first_kick", "global_only_candidate", "ambiguous_events", "genuine_corrective_learn" };
        AudioTestHarness studio;
        for (const auto* name : names)
        {
            const auto fx = studio.resolveFixture (name);
            const auto label = juce::String (name);
            checkFixture (fx, 0);
            if (label == "distorted_bass" || label == "unison_modulated")
                checkFixture (fx, 1);
            // LIGHT can preserve the crest on harmonic material, but cannot
            // track continuous phase on detuned unison; use SUB-TAPER there.
            if (label == "distorted_bass")
                checkFixture (fx, 2);
        }

        beginTest ("Original Per-Hit holds an acquired angle on weak/absent sidechain");
        auto strong = studio.resolveFixture ("same_note_phase_families");
        const auto weak = studio.resolveFixture ("weak_or_missing_kick");
        KickLockAudioProcessor p;
        AudioTestHarness::setParameter (p, "v2_smart_auto", 0);
        studio.prepareProcessor (p);
        const auto acquired = studio.render (p, strong, studio.planLinear (strong));
        const auto held = studio.render (p, weak, studio.planLinear (weak));
        expect (! acquired.frames.empty() && ! held.frames.empty());
        if (! acquired.frames.empty() && ! held.frames.empty())
        {
            const auto& previous = acquired.frames.back();
            expectGreaterThan (AudioSuite::lastHit (previous), 0);
            expectGreaterThan (std::abs (previous.thetaDeg), 0.1f, "hold is not the default angle");
            expect (std::all_of (held.frames.begin(), held.frames.end(), [&] (const auto& frame)
            {
                return AudioSuite::lastHit (frame) == AudioSuite::lastHit (previous)
                    && frame.thetaDeg == previous.thetaDeg;
            }), "no new decisions; previous angle stays exact");
            expect (! held.frames.back().sidechainPresent, "sidechain presence expires");
        }

        beginTest ("Smart Auto releases correction and stays neutral on weak/absent sidechain");
        KickLockAudioProcessor smart;
        studio.prepareProcessor (smart);
        const auto corrected = studio.render (smart, strong, studio.planLinear (strong));
        const auto released = studio.render (smart, weak, studio.planLinear (weak));
        expect (std::any_of (corrected.frames.begin(), corrected.frames.end(), [] (const auto& frame)
        {
            return std::abs (frame.thetaDeg) > 0.1f;
        }), "Smart Auto must correct a real hit before returning to neutral");
        expect (! corrected.frames.empty() && ! released.frames.empty());
        if (! corrected.frames.empty() && ! released.frames.empty())
        {
            const auto last = AudioSuite::lastHit (corrected.frames.back());
            expectGreaterThan (last, 0);
            expect (std::all_of (released.frames.begin(), released.frames.end(), [last] (const auto& frame)
            {
                return AudioSuite::lastHit (frame) == last && frame.thetaDeg == 0.0f;
            }), "weak input must not reapply the previous correction");
            expect (! released.frames.back().sidechainPresent, "sidechain presence expires");
        }

        const auto loop = studio.resolveFixture ("loop_wrap_first_kick");
        checkTransport (studio, loop, studio.planLoop (loop, 11), "10 loop wraps");
        checkTransport (studio, strong, studio.planWithSeek (strong, 0.55), "seek");
        checkTransport (studio, strong, studio.planWithStopStart (strong, 0.4, 32), "stop/start");

        beginTest ("Fused parameter snapping preserves exact neutral audio");
        const auto neutral = studio.resolveFixture ("global_only_candidate");
        KickLockAudioProcessor neutralProcessor;
        studio.prepareProcessor (neutralProcessor);
        // Reproduce the rounding residue of start + interval * step on FMA hosts.
        neutralProcessor.apvts.getRawParameterValue ("delay_ms")->store (std::fma (0.01f, 2000.0f, -20.0f));
        neutralProcessor.apvts.getRawParameterValue ("v2_manual_phase_deg")->store (std::fma (0.1f, 1800.0f, -180.0f));
        const auto neutralRender = studio.render (neutralProcessor, neutral, studio.planLinear (neutral));
        expectExactDry (neutralRender, neutral);
    }

private:
    void expectExactDry (const RenderResult& r, const ResolvedFixture& fx)
    {
        const auto latency = static_cast<size_t> (r.latency);
        expect (r.output.size() > latency && r.output.size() - latency <= fx.bass.size()
            && std::equal (r.output.begin() + r.latency, r.output.end(), fx.bass.begin()),
            "neutral controls preserve the PDC-aligned dry signal exactly");
    }

    void checkFixture (const ResolvedFixture& fx, int rotation)
    {
        const char* rotations[] { "FULL", "SUB-TAPER", "LIGHT" };
        beginTest (juce::String (fx.name) + " STUDIO/PER-HIT/" + rotations[rotation]);
        AudioHarnessConfig cfg;
        cfg.rotation = rotation;
        AudioTestHarness harness (cfg);
        const auto plan = harness.planLinear (fx);
        const auto r = AudioSuite::render (harness, fx, plan);
        expectEquals (r.latency, 4608);
        expect (AudioMetrics::allFinite (r.output));
        expectLessThan (AudioMetrics::peakAbs (r.output), 4.0f);
        expectGreaterThan (AudioMetrics::peakAbs (r.output), 0.05f);
        expectLessThan (AudioSuite::worstBoundaryTransitionScore (r, plan), 4.0);
        expect (! r.frames.empty());
        const auto n = (int) r.output.size() - r.latency;
        expectGreaterThan (n, 0);
        if (n <= 0 || r.frames.empty()) return;
        expectEquals (r.frames.back().rotationMode, rotation);
        if (fx.name == "global_only_candidate")
        {
            expectEquals (AudioSuite::lastHit (r.frames.back()), 0, "no reliable phase decision on this fixture");
            expectExactDry (r, fx);
        }
        else if (fx.name != "weak_or_missing_kick")
            expectGreaterThan (AudioSuite::lastHit (r.frames.back()), 0, "v2 reaches a hit decision");

        std::vector<float> drySum, correctedSum;
        for (int i = 0; i < n; ++i)
        {
            drySum.push_back (fx.kick[(size_t) i] + fx.bass[(size_t) i]);
            correctedSum.push_back (fx.kick[(size_t) i] + r.output[(size_t) (i + r.latency)]);
        }
        const auto dry = AudioMetrics::subEnergy (drySum.data(), n, fx.sampleRate, 200);
        const auto corrected = AudioMetrics::subEnergy (correctedSum.data(), n, fx.sampleRate, 200);
        expectGreaterThan (dry, 0.0);
        if (dry <= 0.0) return;
        const auto deltaDb = 10 * std::log10 (corrected / dry);
        logMessage ("200 Hz low-pass energy dry=" + juce::String (dry, 9)
            + " corrected=" + juce::String (corrected, 9) + " delta=" + juce::String (deltaDb, 9) + " dB");
        // Whole-fixture sum, not the obsolete learned-State/per-event gate.
        expectGreaterThan (corrected / dry, 0.92, "no material loss of low-band energy");
        if (fx.name == "repeatable_multi_note" || fx.name == "rapid_transitions")
            expectGreaterThan (corrected, dry, "known v2 reference fixture improves the dry sum");
    }

    void checkTransport (AudioTestHarness& harness, const ResolvedFixture& fx, const TransportPlan& plan,
                         const juce::String& label)
    {
        beginTest ("Transport continuity: " + label);
        const auto moved = AudioSuite::render (harness, fx, plan);
        const auto linear = AudioSuite::render (harness, fx, AudioSuite::straightTransport (plan));
        expect (AudioMetrics::allFinite (moved.output));
        expectLessThan (AudioMetrics::peakAbs (moved.output), 4.0f);
        expectGreaterThan (AudioMetrics::peakAbs (moved.output), 0.05f);
        expect (moved.output == linear.output, "transport adds no discontinuity beyond the input splice");
        expect (! moved.frames.empty() && AudioSuite::lastHit (moved.frames.back()) > 0,
                "processor continues reporting hits");
    }
};

static AudioAcceptanceTests audioAcceptanceTests;
