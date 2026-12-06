#include "AudioTestHarness.h"

#include "AudioWavIo.h"

#include <chrono>

namespace
{
    juce::File locateRepoChild (const juce::String& relativePath)
    {
        auto dir = juce::File::getCurrentWorkingDirectory();
        for (int i = 0; i < 7; ++i)
        {
            const auto candidate = dir.getChildFile (relativePath);
            if (candidate.isDirectory())
                return candidate;
            dir = dir.getParentDirectory();
        }
        return juce::File::getCurrentWorkingDirectory().getChildFile (relativePath);
    }
}

juce::File AudioTestHarness::fixturesDir()
{
    return juce::File::getCurrentWorkingDirectory().getChildFile ("audio-test-fixtures");
}

juce::File AudioTestHarness::realOverrideDir()
{
    return locateRepoChild ("tests/assets/audio");
}

int AudioTestHarness::nextBlockSize (int blockIndex) const
{
    if (cfg.blockSizeSequence.empty())
        return cfg.blockSize;
    return cfg.blockSizeSequence[(size_t) (blockIndex % (int) cfg.blockSizeSequence.size())];
}

void AudioTestHarness::prepareProcessor (KickLockAudioProcessor& processor) const
{
    setParameter (processor, "v2_align_mode", cfg.align);
    setParameter (processor, "v2_latency_mode", cfg.latency);
    setParameter (processor, "v2_rotation_mode", cfg.rotation);
    processor.enableAllBuses();
    int maxBlock = cfg.blockSize;
    for (int size : cfg.blockSizeSequence)
        maxBlock = std::max (maxBlock, size);
    processor.setRateAndBufferSizeDetails (cfg.sampleRate, maxBlock);
    processor.prepareToPlay (cfg.sampleRate, maxBlock);
}

ResolvedFixture AudioTestHarness::resolveFixture (const std::string& name)
{
    ResolvedFixture fx;
    fx.name = name;
    fx.sampleRate = cfg.sampleRate;

    // Real recorded override wins if both stems exist.
    const auto realBass = realOverrideDir().getChildFile (juce::String (name) + "_bass.wav");
    const auto realKick = realOverrideDir().getChildFile (juce::String (name) + "_kick.wav");
    if (realBass.existsAsFile() && realKick.existsAsFile())
    {
        fx.fromRealOverride = true;
        fx.bass = AudioWavIo::loadMonoAtRate (realBass, cfg.sampleRate);
        fx.kick = AudioWavIo::loadMonoAtRate (realKick, cfg.sampleRate);
        const size_t len = std::min (fx.bass.size(), fx.kick.size());
        fx.bass.resize (len);
        fx.kick.resize (len);
        fx.bassWav = realBass;
        fx.kickWav = realKick;

        // Ground-truth events are only known for generated fixtures.
        return fx;
    }

    if (cfg.requireRealOverride)
        return fx; // caller asserts non-empty and reports the missing override

    const auto gen = generateAudioFixture (name, cfg.sampleRate);
    fx.bass = gen.bass;
    fx.kick = gen.kick;
    fx.events = gen.events;
    fx.bpm = gen.bpm;
    fx.loopStartSample = gen.loopStartSample;
    fx.loopEndSample = gen.loopEndSample;

    // Render to real WAV and load back through the genuine codec.
    auto dir = fixturesDir();
    dir.createDirectory();
    fx.bassWav = dir.getChildFile (juce::String (name) + "_bass.wav");
    fx.kickWav = dir.getChildFile (juce::String (name) + "_kick.wav");
    AudioWavIo::writeMonoWav (fx.bassWav, gen.bass, cfg.sampleRate);
    AudioWavIo::writeMonoWav (fx.kickWav, gen.kick, cfg.sampleRate);
    fx.bass = AudioWavIo::loadMonoAtRate (fx.bassWav, cfg.sampleRate);
    fx.kick = AudioWavIo::loadMonoAtRate (fx.kickWav, cfg.sampleRate);
    const size_t len = std::min (fx.bass.size(), fx.kick.size());
    fx.bass.resize (len);
    fx.kick.resize (len);
    return fx;
}

TransportPlan AudioTestHarness::planLinear (const ResolvedFixture& fx)
{
    TransportPlan plan;
    const int total = fx.totalSamples();
    int64_t hostPos = 0;
    int blockIndex = 0;
    for (int read = 0; read < total; )
    {
        const int n = std::min (nextBlockSize (blockIndex), total - read);
        TransportPlan::Block b;
        b.frame = { hostPos, n, true, false };
        b.fixtureReadStart = read;
        b.numSamples = n;
        plan.blocks.push_back (b);
        hostPos += n;
        read += n;
        ++blockIndex;
    }
    return plan;
}

TransportPlan AudioTestHarness::planLoop (const ResolvedFixture& fx, int iterations)
{
    TransportPlan plan;
    plan.hasLoopRegion = true;
    plan.loopStartSamples = fx.loopStartSample;
    plan.loopEndSamples = fx.effectiveLoopEnd();

    const int loopStart = fx.loopStartSample;
    const int loopEnd = fx.effectiveLoopEnd();
    int blockIndex = 0;

    for (int iter = 0; iter < iterations; ++iter)
    {
        int64_t hostPos = loopStart; // each iteration reports the host position back at loopStart
        for (int read = loopStart; read < loopEnd; )
        {
            const int n = std::min (nextBlockSize (blockIndex), loopEnd - read);
            TransportPlan::Block b;
            b.frame = { hostPos, n, true, true }; // isLooping true throughout
            b.fixtureReadStart = read;
            b.numSamples = n;
            plan.blocks.push_back (b);
            hostPos += n;
            read += n;
            ++blockIndex;
        }
    }
    return plan;
}

TransportPlan AudioTestHarness::planWithSeek (const ResolvedFixture& fx, double seekAtFraction)
{
    TransportPlan plan;
    const int total = fx.totalSamples();
    const int seekAt = juce::jlimit (0, total - 1, (int) std::lround ((double) total * seekAtFraction));
    // Jump the fixture read position and report the matching host seek.
    const int seekTarget = juce::jlimit (0, total - 1, (int) std::lround ((double) total * 0.15));

    int64_t hostPos = 0;
    int blockIndex = 0;
    bool seeked = false;
    for (int read = 0; read < total; )
    {
        if (! seeked && read >= seekAt)
        {
            read = seekTarget;
            hostPos = seekTarget; // non-contiguous host jump, not looping -> Seek
            seeked = true;
        }
        const int n = std::min (nextBlockSize (blockIndex), total - read);
        TransportPlan::Block b;
        b.frame = { hostPos, n, true, false };
        b.fixtureReadStart = read;
        b.numSamples = n;
        plan.blocks.push_back (b);
        hostPos += n;
        read += n;
        ++blockIndex;
        if (seeked && read >= total) break;
        if (seeked && read >= seekTarget + (total - seekAt)) break; // render a comparable tail then stop
    }
    return plan;
}

TransportPlan AudioTestHarness::planWithStopStart (const ResolvedFixture& fx, double stopAtFraction, int silentBlocks)
{
    TransportPlan plan;
    const int total = fx.totalSamples();
    const int stopAt = juce::jlimit (0, total - 1, (int) std::lround ((double) total * stopAtFraction));
    int64_t hostPos = 0;
    int blockIndex = 0;
    bool inserted = false;
    for (int read = 0; read < total; )
    {
        const int n = std::min (nextBlockSize (blockIndex), total - read);
        if (! inserted && read >= stopAt)
        {
            // Send silence while the host position is stopped.
            for (int s = 0; s < silentBlocks; ++s)
            {
                TransportPlan::Block sb;
                sb.frame = { hostPos, n, false /*not playing*/, false };
                sb.fixtureReadStart = read;
                sb.numSamples = n;
                sb.feedSilence = true; // a stopped transport presents silence, not live audio
                plan.blocks.push_back (sb);
                ++blockIndex;
            }
            inserted = true;
        }
        TransportPlan::Block b;
        b.frame = { hostPos, n, true, false };
        b.fixtureReadStart = read;
        b.numSamples = n;
        plan.blocks.push_back (b);
        hostPos += n;
        read += n;
        ++blockIndex;
    }
    return plan;
}

RenderResult AudioTestHarness::render (KickLockAudioProcessor& processor, const ResolvedFixture& fx,
                                       const TransportPlan& plan)
{
    RenderResult result;
    const int channels = juce::jmax (processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels());
    const int total = fx.totalSamples();

    TestPlayHead playHead (cfg.sampleRate, fx.bpm);
    if (plan.hasLoopRegion)
        playHead.setLoopRegion (plan.loopStartSamples, plan.loopEndSamples);
    processor.setPlayHead (&playHead);

    result.latency = processor.getLatencySamples();
    const auto wallStart = std::chrono::steady_clock::now();

    for (int blockIndex = 0; blockIndex < (int) plan.blocks.size(); ++blockIndex)
    {
        const auto& block = plan.blocks[(size_t) blockIndex];
        playHead.setFrame (block.frame);

        const int n = block.numSamples;
        juce::AudioBuffer<float> buffer (channels, n);
        buffer.clear();
        for (int i = 0; i < n; ++i)
        {
            const int readIndex = block.fixtureReadStart + i;
            const float b = (! block.feedSilence && readIndex >= 0 && readIndex < total) ? fx.bass[(size_t) readIndex] : 0.0f;
            const float k = (! block.feedSilence && readIndex >= 0 && readIndex < total) ? fx.kick[(size_t) readIndex] : 0.0f;
            buffer.setSample (0, i, b);
            if (channels > 1) buffer.setSample (1, i, b);
            if (channels > 2) buffer.setSample (2, i, k);
            if (channels > 3) buffer.setSample (3, i, k);
            result.dryBassReference.push_back (b);
        }
        juce::MidiBuffer midi;
        processor.processBlock (buffer, midi);

        for (int i = 0; i < n; ++i)
            result.output.push_back (buffer.getSample (0, i));

        kicklock::v2::ScopeFrame frame {};
        if (processor.readScopeFrame (frame))
            result.frames.push_back (frame);
    }

    processor.setPlayHead (nullptr);

    const auto wallEnd = std::chrono::steady_clock::now();
    result.wallSeconds = std::chrono::duration<double> (wallEnd - wallStart).count();
    result.processedSeconds = (double) result.output.size() / cfg.sampleRate;
    return result;
}
