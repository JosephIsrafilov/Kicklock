#include "TestCommon.h"
#include "audio/AudioWavIo.h"
#include "audio/AudioMetrics.h"
#include "dsp/v2/ScopeFrame.h"

// Optional recorded stems, separate from the deterministic audio fixtures.
namespace
{
    juce::File findAssetFile (const char* filename)
    {
        auto directory = juce::File::getCurrentWorkingDirectory();
        for (int i = 0; i < 6; ++i)
        {
            const auto candidate = directory.getChildFile ("tests/assets").getChildFile (filename);
            if (candidate.existsAsFile())
                return candidate;
            directory = directory.getParentDirectory();
        }
        return {};
    }

    struct RealLoopMaterial
    {
        bool available = false;
        std::vector<float> bass;
        std::vector<float> kick;
        juce::String unavailableReason;
    };

    RealLoopMaterial loadRealLoop (double sampleRate)
    {
        RealLoopMaterial material;
        const auto kickFile = findAssetFile ("real_kick.wav");
        const auto bassFile = findAssetFile ("real_bass.wav");

        if (! kickFile.existsAsFile() || ! bassFile.existsAsFile())
        {
            material.unavailableReason =
                "Missing required real-audio fixtures: tests/assets/real_kick.wav and/or "
                "tests/assets/real_bass.wav.";
            return material;
        }

        auto bass = AudioWavIo::loadMonoAtRate (bassFile, sampleRate);
        auto kick = AudioWavIo::loadMonoAtRate (kickFile, sampleRate);
        if (bass.empty() || kick.empty())
        {
            material.unavailableReason = "Undecodable real-audio fixtures: tests/assets/real_kick.wav and/or tests/assets/real_bass.wav.";
            return material;
        }

        const size_t length = std::min (bass.size(), kick.size());
        bass.resize (length);
        kick.resize (length);

        material.available = true;
        material.bass = std::move (bass);
        material.kick = std::move (kick);
        return material;
    }

    // Feeds bass on the main bus (channels 0/1) and kick on the sidechain bus
    // (channels 2/3) -- the same routing ProcessorTests.cpp's fillBass/
    // fillKickSidechain use -- in blockSize chunks, exactly like a host
    // would. Optionally captures the processed main-out channel 0.
    void feedRealMaterial (KickLockAudioProcessor& p,
                           const std::vector<float>& bass,
                           const std::vector<float>& kick,
                           int blockSize,
                           std::vector<float>* capturedOutput = nullptr)
    {
        const int total = (int) std::min (bass.size(), kick.size());
        for (int offset = 0; offset < total; offset += blockSize)
        {
            const int n = std::min (blockSize, total - offset);
            juce::AudioBuffer<float> buffer (juce::jmax (p.getTotalNumInputChannels(),
                                                         p.getTotalNumOutputChannels()), n);
            buffer.clear();
            for (int i = 0; i < n; ++i)
            {
                const float b = bass[(size_t) (offset + i)];
                const float k = kick[(size_t) (offset + i)];
                buffer.setSample (0, i, b);
                if (buffer.getNumChannels() > 1) buffer.setSample (1, i, b);
                if (buffer.getNumChannels() > 2) buffer.setSample (2, i, k);
                if (buffer.getNumChannels() > 3) buffer.setSample (3, i, k);
            }
            juce::MidiBuffer midi;
            p.processBlock (buffer, midi);
            if (capturedOutput != nullptr)
                for (int i = 0; i < n; ++i)
                    capturedOutput->push_back (buffer.getSample (0, i));
        }
    }

    bool requireRealAudioFixtures() noexcept
    {
        return juce::SystemStats::getEnvironmentVariable ("KICKLOCK_REQUIRE_REAL_AUDIO_FIXTURES", {}) == "1";
    }
}

class RealAudioPluginIntegrationTests : public juce::UnitTest
{
public:
    RealAudioPluginIntegrationTests() : juce::UnitTest ("Real-audio plugin integration", "RealAudio") {}

    void runTest() override
    {
        const auto material = loadRealLoop (kSampleRate);
        const bool fixturesRequired = requireRealAudioFixtures();

        beginTest ("Real kick/bass stems are present");
        if (! material.available)
        {
            logMessage ("REAL_AUDIO_STATUS: UNVERIFIED. " + material.unavailableReason);
            if (fixturesRequired)
                expect (false, "KICKLOCK_REQUIRE_REAL_AUDIO_FIXTURES=1 requires decodable tests/assets/real_kick.wav and tests/assets/real_bass.wav.");
            return; // Explicit skip: no expect() calls, so this reports as
                    // 0 assertions rather than a false pass or a build break.
        }
        logMessage ("REAL_AUDIO_STATUS: VERIFIED. Using supplied recorded kick/bass stems.");
        expect (material.bass.size() == material.kick.size());
        expectGreaterThan ((int) material.bass.size(), (int) (kSampleRate * 1.0),
                           "loop should be at least ~1s of real material");

        beginTest ("Recorded stems render cleanly through v2 across host block sizes");
        std::vector<float> reference;
        for (int blockSize : { 64, 256, 512, 1024 })
        {
            KickLockAudioProcessor processor;
            processor.enableAllBuses();
            processor.setRateAndBufferSizeDetails (kSampleRate, blockSize);
            processor.prepareToPlay (kSampleRate, blockSize);
            std::vector<float> output;
            feedRealMaterial (processor, material.bass, material.kick, blockSize, &output);
            expectEquals (processor.getLatencySamples(), 4608);
            expect (AudioMetrics::allFinite (output));
            expectLessThan (AudioMetrics::peakAbs (output), 4.0f);
            expectGreaterThan (AudioMetrics::peakAbs (output), 0.0f);
            if (reference.empty())
            {
                kicklock::v2::ScopeFrame frame {};
                expect (processor.readScopeFrame (frame) && frame.triggerLocked, "scope locks to the recorded sidechain");
                reference = std::move (output);
            }
            else
                expect (output == reference, "fresh instance and different partitions render identically");
        }
    }
};

static RealAudioPluginIntegrationTests realAudioPluginIntegrationTests;
