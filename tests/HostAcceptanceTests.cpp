#include "TestCommon.h"
#include "audio/AudioMetrics.h"
#include "audio/TestPlayHead.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <memory>

namespace
{
constexpr double kRates[] = { 44100.0, 48000.0, 96000.0 };
constexpr int kBlocks[] = { 64, 128, 256, 512 };
constexpr float kPeakLimit = 6.0f;

struct HostedSidechainFixture
{
    static constexpr double kEventSpacingSeconds = 0.120;
    static constexpr int kEventCount = 12;
    double sampleRate = 48000.0;
    int eventSpacing = 0;
    std::vector<float> bass, kick;
    std::vector<int> eventSamples;

    explicit HostedSidechainFixture (double rate) : sampleRate (rate)
    {
        eventSpacing = (int) std::lround (sampleRate * kEventSpacingSeconds);
        bass.resize ((size_t) (eventSpacing * (kEventCount + 2)));
        kick.resize (bass.size());
        for (int i = 0; i < (int) bass.size(); ++i)
            bass[(size_t) i] = 0.25f * std::sin ((float) (2.0 * juce::MathConstants<double>::pi * 50.0 * i / sampleRate));

        const int burstSamples = (int) std::lround (sampleRate * 0.020);
        for (int event = 0; event < kEventCount; ++event)
        {
            const int start = (event + 1) * eventSpacing;
            eventSamples.push_back (start);
            for (int local = 0; local < burstSamples && start + local < (int) kick.size(); ++local)
            {
                const double seconds = (double) local / sampleRate;
                kick[(size_t) (start + local)] = (float) (0.82 * std::exp (-seconds / 0.003)
                    * std::sin (2.0 * juce::MathConstants<double>::pi * 65.0 * seconds));
            }
        }

    }
};

HostedSidechainFixture makeHostedSidechainFixture (double sampleRate)
{
    return HostedSidechainFixture { sampleRate };
}

std::unique_ptr<juce::AudioPluginInstance> instantiate (juce::AudioPluginFormatManager& formats,
                                                          const juce::PluginDescription& description,
                                                          double rate, int block,
                                                          juce::String& error)
{
    return formats.createPluginInstance (description, rate, block, error);
}

bool configureStereoSidechain (juce::AudioPluginInstance& instance)
{
    instance.enableAllBuses();
    auto layout = instance.getBusesLayout();
    if (layout.inputBuses.size() < 2 || layout.outputBuses.isEmpty())
        return false;
    layout.inputBuses.set (0, juce::AudioChannelSet::stereo());
    layout.inputBuses.set (1, juce::AudioChannelSet::stereo());
    layout.outputBuses.set (0, juce::AudioChannelSet::stereo());
    return instance.setBusesLayout (layout);
}

double waveformDistance (const std::vector<float>& a, const std::vector<float>& b,
                         int start, int count)
{
    if (a.size() != b.size() || start < 0 || count <= 0 || start + count > (int) a.size())
        return std::numeric_limits<double>::infinity();
    double sumSquares = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const double delta = (double) a[(size_t) (start + i)] - b[(size_t) (start + i)];
        sumSquares += delta * delta;
    }
    return std::sqrt (sumSquares / (double) count);
}

double settledMedianDistance (const std::vector<float>& a, const std::vector<float>& b,
                              const HostedSidechainFixture& fixture, int latencySamples)
{
    std::vector<double> distances;
    constexpr int kWarmupEvents = 4;
    const int window = (int) std::lround (fixture.sampleRate * 0.030);
    for (int event = kWarmupEvents; event < (int) fixture.eventSamples.size(); ++event)
    {
        const int start = fixture.eventSamples[(size_t) event] + latencySamples;
        if (start + window <= (int) a.size() && start + window <= (int) b.size())
            distances.push_back (waveformDistance (a, b, start, window));
    }
    std::sort (distances.begin(), distances.end());
    return distances.empty() ? std::numeric_limits<double>::infinity()
                             : distances[distances.size() / 2];
}

bool installComponentState (juce::AudioPluginInstance& instance, int latency, int alignMode = 0,
                            float delayMs = 0.0f, float polarity = 0.0f, float duckMode = 1.0f,
                            float duckAmount = 65.0f, float retriggerMs = 80.0f, bool autoDuck = false)
{
    juce::MemoryBlock state, componentState;
    instance.getStateInformation (state);
    const auto hostXml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    auto* component = hostXml != nullptr ? hostXml->getChildByName ("IComponent") : nullptr;
    if (component == nullptr || ! componentState.fromBase64Encoding (component->getAllSubText()))
        return false;
    const auto xml = juce::AudioProcessor::getXmlFromBinary (componentState.getData(), (int) componentState.getSize());
    if (xml == nullptr)
        return false;
    auto tree = juce::ValueTree::fromXml (*xml);
    const auto set = [&] (const char* id, float value)
    {
        for (auto child : tree)
            if (child.hasType ("PARAM") && child["id"].toString() == id)
            {
                child.setProperty ("value", value, nullptr);
                return;
            }
        tree.appendChild (juce::ValueTree ("PARAM", { { "id", id }, { "value", value } }), nullptr);
    };
    set ("v2_align_mode", (float) alignMode);
    set ("v2_latency_mode", (float) latency);
    set ("v2_duck_mode", duckMode);
    set ("v2_duck_amount", duckAmount);
    set ("v2_duck_auto", autoDuck ? 1.0f : 0.0f);
    set ("v2_retrigger_ms", retriggerMs);
    set ("delay_ms", delayMs);
    set ("polarity_invert", polarity);
    juce::MemoryBlock encoded, hostEncoded;
    juce::AudioProcessor::copyXmlToBinary (*tree.createXml(), encoded);
    component->deleteAllTextElements();
    component->addTextElement (encoded.toBase64Encoding());
    juce::AudioProcessor::copyXmlToBinary (*hostXml, hostEncoded);
    instance.setStateInformation (hostEncoded.getData(), (int) hostEncoded.getSize());
    return true;
}
enum class HostedKickRoute { Sidechain, Antiphase, Silent, WrongChannel };

const char* routeName (HostedKickRoute route)
{
    switch (route)
    {
        case HostedKickRoute::Sidechain: return "positive";
        case HostedKickRoute::Antiphase: return "antiphase";
        case HostedKickRoute::Silent: return "silent";
        case HostedKickRoute::WrongChannel: return "wrong-channel";
    }
    return "unknown";
}

struct ChannelSignalInfo
{
    double rms = 0.0;
    float peak = 0.0f;
    int firstNonZero = -1;
    bool silent = true;
};

ChannelSignalInfo measureChannel (const float* samples, int count)
{
    ChannelSignalInfo result;
    double sumSquares = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const float sample = samples[i];
        sumSquares += (double) sample * sample;
        result.peak = juce::jmax (result.peak, std::abs (sample));
        if (sample != 0.0f && result.firstNonZero < 0)
            result.firstNonZero = i;
    }
    result.silent = result.firstNonZero < 0;
    result.rms = std::sqrt (sumSquares / juce::jmax (1, count));
    return result;
}

juce::String describeBus (juce::AudioPluginInstance& instance, juce::AudioBuffer<float>& processBuffer,
                          bool input, int index)
{
    auto* bus = instance.getBus (input, index);
    if (bus == nullptr)
        return input ? "input-missing" : "output-missing";

    const auto view = instance.getBusBuffer (processBuffer, input, index);
    juce::String text = (input ? "input" : "output") + juce::String (index)
        + " name=" + bus->getName()
        + " enabled=" + juce::String ((int) bus->isEnabled())
        + " layout=" + bus->getCurrentLayout().getDescription()
        + " channels=" + juce::String (view.getNumChannels())
        + " flattenedFirst=" + juce::String (instance.getChannelIndexInProcessBlockBuffer (input, index, 0));
    for (int channel = 0; channel < view.getNumChannels(); ++channel)
    {
        const auto signal = measureChannel (view.getReadPointer (channel), view.getNumSamples());
        text += " ch" + juce::String (channel)
            + " rms=" + juce::String (signal.rms, 7)
            + " peak=" + juce::String (signal.peak, 7)
            + " first=" + juce::String (signal.firstNonZero)
            + " silent=" + juce::String ((int) signal.silent);
    }
    return text;
}

std::vector<float> process (juce::AudioPluginInstance& instance, const HostedSidechainFixture& fixture,
                            int block, HostedKickRoute route, TestPlayHead* playHead = nullptr,
                            juce::String* firstBlockInput = nullptr)
{
    instance.prepareToPlay (fixture.sampleRate, block);
    instance.setPlayHead (playHead);
    juce::MidiBuffer midi;
    std::vector<float> rendered;
    const int total = (int) fixture.bass.size();
    jassert (fixture.bass.size() == fixture.kick.size());
    const int diagnosticOffset = fixture.eventSamples.empty() ? 0
        : fixture.eventSamples.front() / block * block;
    for (int offset = 0; offset < total; offset += block)
    {
        const int n = juce::jmin (block, total - offset);
        if (playHead != nullptr)
            playHead->setFrame ({ offset, n, true, false });
        const int requiredChannels = juce::jmax (instance.getTotalNumInputChannels(), instance.getTotalNumOutputChannels());
        juce::AudioBuffer<float> audio (requiredChannels, n);
        audio.clear();
        juce::AudioBuffer<float> offBusKick (route == HostedKickRoute::WrongChannel ? 1 : 0, n);
        const auto mainOffset = instance.getChannelIndexInProcessBlockBuffer (true, 0, 0);
        const auto sidechainOffset = instance.getChannelIndexInProcessBlockBuffer (true, 1, 0);
        for (int i = 0; i < n; ++i)
        {
            const int source = offset + i;
            const float bass = fixture.bass[(size_t) source];
            const float kick = fixture.kick[(size_t) source];
            audio.setSample (mainOffset, i, bass); audio.setSample (mainOffset + 1, i, bass);
            if (route == HostedKickRoute::Sidechain || route == HostedKickRoute::Antiphase)
            {
                audio.setSample (sidechainOffset, i, kick);
                audio.setSample (sidechainOffset + 1, i, route == HostedKickRoute::Antiphase ? -kick : kick);
            }
            else if (route == HostedKickRoute::WrongChannel)
                offBusKick.setSample (0, i, kick);
        }
        if (offset == diagnosticOffset)
        {
            auto inputDescription = "sourceOffset=" + juce::String (offset)
                + " processChannels=" + juce::String (audio.getNumChannels())
                + " inputBuses=" + juce::String (instance.getBusCount (true))
                + " outputBuses=" + juce::String (instance.getBusCount (false))
                + " " + describeBus (instance, audio, true, 0)
                + " " + describeBus (instance, audio, true, 1);
            if (route == HostedKickRoute::WrongChannel)
            {
                const auto misplaced = measureChannel (offBusKick.getReadPointer (0), n);
                inputDescription += " offBusKick rms=" + juce::String (misplaced.rms, 7)
                    + " peak=" + juce::String (misplaced.peak, 7)
                    + " first=" + juce::String (misplaced.firstNonZero);
            }
            if (firstBlockInput != nullptr)
                *firstBlockInput = "host-route=" + juce::String (routeName (route)) + " " + inputDescription;
        }
        instance.processBlock (audio, midi);
        for (int i = 0; i < n; ++i) rendered.push_back (audio.getSample (0, i));
    }
    instance.setPlayHead (nullptr);
    instance.releaseResources();
    return rendered;
}
}

class HostAcceptanceTests final : public juce::UnitTest
{
public:
    HostAcceptanceTests() : juce::UnitTest ("HostAcceptance", "HostAcceptance") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        beginTest ("Built VST3 discovery and project-version metadata");
        const juce::File bundle (KICKLOCK_HOST_VST3_PATH), module (KICKLOCK_HOST_VST3_MODULE);
        expect (bundle.isDirectory(), bundle.getFullPathName());
        expect (module.existsAsFile() && module.isAChildOf (bundle), module.getFullPathName());
        if (! bundle.isDirectory() || ! module.existsAsFile()) return;
        juce::AudioPluginFormatManager formats;
        formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
        juce::KnownPluginList known;
        juce::OwnedArray<juce::PluginDescription> found;
        expect (known.scanAndAddFile (bundle.getFullPathName(), false, found, *formats.getFormat (0)),
                "JUCE scans the real bundle");
        expectEquals (found.size(), 1);
        if (found.size() != 1) return;
        const auto description = *found[0];
        expectEquals (description.name, juce::String ("KickLock"));
        expectEquals (description.manufacturerName, juce::String ("OpenSource"));
        expectEquals (description.version, juce::String (JucePlugin_VersionString));
        expectEquals (description.pluginFormatName, juce::String ("VST3"));
        expect (! description.isInstrument && description.uniqueId != 0);
        const auto open = [&] () -> std::unique_ptr<juce::AudioPluginInstance>
        {
            juce::String error;
            auto instance = instantiate (formats, description, 48000.0, 256, error);
            expect (instance != nullptr, "VST3 instantiate: " + error);
            if (instance != nullptr && ! configureStereoSidechain (*instance))
            {
                expect (false, "configure stereo main and sidechain");
                return {};
            }
            return instance;
        };
        auto instance = open();
        if (instance == nullptr) return;
        expectEquals (instance->getBusCount (true), 2);
        expect (instance->getBus (true, 1)->isEnabled());

        beginTest ("Real sidechain changes audio; silent and unrouted inputs do not");
        const auto fixture = makeHostedSidechainFixture (48000);
        expect (installComponentState (*instance, 0));
        TestPlayHead play (48000.0, 120.0);
        const auto withKick = process (*instance, fixture, 256, HostedKickRoute::Sidechain, &play);
        const auto silent = process (*instance, fixture, 256, HostedKickRoute::Silent);
        const auto wrong = process (*instance, fixture, 256, HostedKickRoute::WrongChannel);
        expect (AudioMetrics::allFinite (withKick) && AudioMetrics::allFinite (silent));
        expectLessThan (AudioMetrics::peakAbs (withKick), kPeakLimit);
        expectGreaterThan (settledMedianDistance (withKick, silent, fixture, 4608), 1.0e-5);
        expect (silent == wrong);

        beginTest ("Host PDC and finite output across rate/block/latency modes");
        for (const auto rate : kRates)
            for (const auto block : kBlocks)
                for (int mode : { 0, 1, 2 })
                {
                    expect (installComponentState (*instance, mode));
                    const auto audio = process (*instance, makeHostedSidechainFixture (rate), block, HostedKickRoute::Sidechain);
                    const auto expected = mode == 0 ? (int) std::lround (rate * 0.096)
                        : mode == 1 ? (rate <= 48000 ? 2048 : 4096) : 0;
                    expectEquals (instance->getLatencySamples(), expected,
                                  "rate=" + juce::String (rate) + " mode=" + juce::String (mode));
                    expect (AudioMetrics::allFinite (audio));
                    expectLessThan (AudioMetrics::peakAbs (audio), kPeakLimit);
                    expectGreaterThan (AudioMetrics::peakAbs (audio), 0.05f);
                }

        beginTest ("Hosted Low-Only nulls at unity; Auto and wide stereo are deterministic");
        auto tones = fixture;
        for (const auto frequency : {50., 80., 140.})
        {
            for (std::size_t i = 0; i < tones.bass.size(); ++i)
                tones.bass[i] = static_cast<float>(0.3 * std::sin(2.0 * juce::MathConstants<double>::pi
                    * frequency * static_cast<double>(i) / fixture.sampleRate));
            expect (installComponentState (*instance, 0, 2, 0, 0, 2, 1));
            const auto lowAtUnity = process (*instance, tones, 256, HostedKickRoute::Silent);
            expect (installComponentState (*instance, 0, 2, 0, 0, 0, 1));
            const auto off = process (*instance, tones, 256, HostedKickRoute::Silent);
            expect (lowAtUnity == off, "bit null; Hz=" + juce::String (frequency));
        }
        expect (installComponentState (*instance, 0, 0, 0, 0, 0, 70));
        const auto wideWithDuckOff = process (*instance, fixture, 256, HostedKickRoute::Antiphase);
        const auto wideDry = process (*instance, fixture, 256, HostedKickRoute::Silent);
        expect (wideWithDuckOff == wideDry, "anti-phase kick must not invent a rotation");
        expect (installComponentState (*instance, 0, 0, 0, 0, 0, 70, 80, true));
        const auto wideAuto = process (*instance, fixture, 256, HostedKickRoute::Antiphase);
        expect (AudioMetrics::allFinite (wideAuto));
        expectGreaterThan (settledMedianDistance (wideAuto, wideDry, fixture, 4608), 1.0e-4);
        expect (installComponentState (*instance, 0, 0, 0, 0, 2, 70));
        const auto explicitLow = process (*instance, fixture, 256, HostedKickRoute::Antiphase);
        expect (wideAuto == explicitLow, "no editor required for Auto = Low-Only");

        beginTest ("A fast pitch dive keeps its click and still wins in the body");
        auto pitchDive = fixture;
        constexpr int start = 24000;
        pitchDive.bass.resize (48000);
        pitchDive.kick.assign (pitchDive.bass.size(), 0.0f);
        pitchDive.eventSamples = {start};
        const auto pi = juce::MathConstants<double>::pi;
        for (int n = 0; n < (int) pitchDive.bass.size(); ++n)
        {
            pitchDive.bass[(std::size_t) n] = static_cast<float>(-0.3 * std::sin (2 * pi * 50 * n / 48000));
            if (n >= start && n < start + 8640)
            {
                const auto seconds = (n - start) / 48000.0;
                pitchDive.kick[(std::size_t) n] = static_cast<float>(0.3 * std::exp (-12 * seconds)
                    * std::sin (2 * pi * (50 * seconds + 1.08 * (1 - std::exp (-seconds / 0.012)))));
            }
        }
        expect (installComponentState (*instance, 0, 2, 0, 0, 0, 0));
        const auto before = process (*instance, pitchDive, 128, HostedKickRoute::Sidechain);
        expect (installComponentState (*instance, 0, 0, 0, 0, 0, 0));
        const auto aligned = process (*instance, pitchDive, 128, HostedKickRoute::Sidechain);
        const auto sumGain = [&] (int first, int last)
        {
            double dry = 0, wet = 0;
            for (int n = start + first; n < start + last; ++n)
            {
                const auto i = (std::size_t) n;
                const auto d = before[i + 4608] + pitchDive.kick[i];
                const auto w = aligned[i + 4608] + pitchDive.kick[i];
                dry += (double) d * d;
                wet += (double) w * w;
            }
            return 10.0 * std::log10 (wet / dry);
        };
        expectWithinAbsoluteError (sumGain (0, 720), 0.0, 0.01, "first 15 ms stays dry");
        expectGreaterThan (sumGain (720, 3120), 6.0, "body still recovers cancellation");
        beginTest ("Hosted v2 state survives destroy/recreate; truncated state is ignored");
        expect (installComponentState (*instance, 0));
        juce::MemoryBlock saved;
        instance->getStateInformation (saved);
        expectGreaterThan ((int) saved.getSize(), 8);
        instance.reset();
        instance = open();
        if (instance == nullptr) return;
        instance->setStateInformation (saved.getData(), (int) saved.getSize());
        expect (process (*instance, fixture, 256, HostedKickRoute::Sidechain) == withKick,
                "restored audio matches v2 original");
        instance->setStateInformation (saved.getData(), juce::jmin (8, (int) saved.getSize()));
        expect (process (*instance, fixture, 256, HostedKickRoute::Sidechain) == withKick,
                "malformed binary must not change the current state");

        beginTest ("Hosted v2 static manual delay and polarity match expected output");
        expect (installComponentState (*instance, 0, 2, -4.0f, 1.0f, 0.0f, 0.0f, 120.0f));
        const auto staticManual = process (*instance, fixture, 256, HostedKickRoute::Sidechain);
        expectEquals (instance->getLatencySamples(), 4608);
        expect (AudioMetrics::allFinite (staticManual));
        expect (staticManual == process (*instance, fixture, 256, HostedKickRoute::Silent));
        // A signed -4 ms delay and polarity inversion on the settled 50 Hz bass.
        const int probe = 3500;
        expectWithinAbsoluteError (staticManual[(size_t) probe + 4608], -fixture.bass[(size_t) probe + 192], 0.005f);

        beginTest ("Hosted factory preset selection stays consistent");
        expectEquals (instance->getNumPrograms(), 6);
        instance->setCurrentProgram (4);
        expectEquals (instance->getCurrentProgram(), 4);
        const auto livePresetAudio = process (*instance, fixture, 256, HostedKickRoute::Silent);
        expectEquals (instance->getLatencySamples(), 0);
        expect (AudioMetrics::allFinite (livePresetAudio));

        beginTest ("100 hosted instance lifecycles");
        auto shortFixture = fixture;
        shortFixture.bass.resize (5760);
        shortFixture.kick.resize (5760);
        for (int i = 0; i < 100; ++i)
            if (auto cycle = open())
                expect (AudioMetrics::allFinite (process (*cycle, shortFixture, 64, HostedKickRoute::Silent)));
    }
};

static HostAcceptanceTests hostAcceptanceTests;
