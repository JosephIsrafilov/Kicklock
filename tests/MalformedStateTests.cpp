#include "TestCommon.h"

#include <limits>
#include <memory>
#include <random>

namespace
{
struct StateBinaryCodec : juce::AudioProcessor
{
    using juce::AudioProcessor::copyXmlToBinary;
    using juce::AudioProcessor::getXmlFromBinary;
};

juce::ValueTree decode (const juce::MemoryBlock& binary)
{
    std::unique_ptr<juce::XmlElement> xml (
        StateBinaryCodec::getXmlFromBinary (binary.getData(), (int) binary.getSize()));
    return xml != nullptr ? juce::ValueTree::fromXml (*xml) : juce::ValueTree {};
}

juce::MemoryBlock encode (const juce::ValueTree& tree)
{
    juce::MemoryBlock binary;
    std::unique_ptr<juce::XmlElement> xml (tree.createXml());
    StateBinaryCodec::copyXmlToBinary (*xml, binary);
    return binary;
}

void setParamProp (juce::ValueTree& root, const juce::String& id, const juce::var& value)
{
    for (int i = 0; i < root.getNumChildren(); ++i)
    {
        auto child = root.getChild (i);
        if (child.hasType ("PARAM") && child.getProperty ("id").toString() == id)
        {
            child.setProperty ("value", value, nullptr);
            return;
        }
    }
    juce::ValueTree child ("PARAM");
    child.setProperty ("id", id, nullptr);
    child.setProperty ("value", value, nullptr);
    root.appendChild (child, nullptr);
}

bool audioOutputIsFinite (KickLockAudioProcessor& processor)
{
    juce::AudioBuffer<float> buffer (4, 128);
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        const float value = std::sin ((float) sample * 0.07f) * 0.2f;
        buffer.setSample (0, sample, value);
        buffer.setSample (1, sample, value);
        buffer.setSample (2, sample, sample == 16 ? 0.8f : 0.0f);
        buffer.setSample (3, sample, sample == 16 ? 0.8f : 0.0f);
    }
    juce::MidiBuffer midi;
    processor.processBlock (buffer, midi);
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            if (! std::isfinite (buffer.getSample (channel, sample)))
                return false;
    return true;
}

bool parametersAreFiniteAndBounded (const KickLockAudioProcessor& processor)
{
    for (auto* base : processor.getParameters())
    {
        auto* param = dynamic_cast<juce::RangedAudioParameter*> (base);
        if (param == nullptr)
            continue;
        const auto raw = processor.apvts.getRawParameterValue (param->getParameterID());
        if (raw == nullptr)
            return false;
        const float value = raw->load();
        const auto range = param->getNormalisableRange();
        if (! std::isfinite (value) || value < range.start - 1.0e-5f || value > range.end + 1.0e-5f)
            return false;
    }
    return true;
}
} // namespace

class MalformedStateTests final : public juce::UnitTest
{
public:
    MalformedStateTests() : juce::UnitTest ("MalformedState", "Fuzz") {}

    void runTest() override
    {
        beginTest ("Malformed, non-finite, out-of-range, and unknown-version v2 state fail safely");
        KickLockAudioProcessor processor;
        processor.enableAllBuses();
        processor.prepareToPlay (48000.0, 128);

        auto* phaseParam = processor.apvts.getParameter ("v2_manual_phase_deg");
        auto* delayParam = processor.apvts.getParameter ("delay_ms");
        phaseParam->setValueNotifyingHost (phaseParam->convertTo0to1 (42.5f));
        delayParam->setValueNotifyingHost (delayParam->convertTo0to1 (-3.25f));
        processor.setUiScale (1.25f);
        processor.setProView (true);

        juce::MemoryBlock baseline;
        processor.getStateInformation (baseline);

        struct BypassProbe final : juce::AudioProcessorParameter::Listener
        {
            bool spurious = false;
            void parameterValueChanged (int, float v) override { spurious |= v > 0.5f; }
            void parameterGestureChanged (int, bool) override {}
        } probe;
        auto* bypass = processor.getBypassParameter();
        bypass->addListener (&probe);
        processor.setStateInformation (baseline.getData(), int (baseline.getSize()));
        bypass->removeListener (&probe);
        expect (! probe.spurious, "Restoring an active plugin never sends bypass-on");

        juce::AudioBuffer<float> damaged (4, 128);
        juce::MidiBuffer midi;
        for (int block = 0; block < 64; ++block)
        {
            damaged.clear();
            if (block == 0)
            {
                damaged.setSample (0, 5, std::numeric_limits<float>::quiet_NaN());
                damaged.setSample (3, 9, std::numeric_limits<float>::infinity());
            }
            processor.processBlock (damaged, midi);
            bool safe = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 128; ++i)
                    safe &= std::isfinite (damaged.getSample (ch, i));
            expect (safe, "Invalid input cannot contaminate the delayed output");
        }

        const auto expectSafeAndRecover = [&] (const juce::MemoryBlock& payload, bool expectUnchanged, const juce::String& label)
        {
            processor.setStateInformation (payload.getData(), (int) payload.getSize());
            expect (parametersAreFiniteAndBounded (processor), label + ": parameters stay finite and in range");
            expect (std::isfinite (processor.getUiScale()) && processor.getUiScale() >= 0.8f && processor.getUiScale() <= 1.75f,
                    label + ": UI scale stays bounded");
            expect (audioOutputIsFinite (processor), label + ": audio remains finite");
            if (expectUnchanged)
            {
                expectWithinAbsoluteError (processor.apvts.getRawParameterValue ("v2_manual_phase_deg")->load(), 42.5f, 1.0e-3f,
                                           label + ": rejected payload preserves manual phase");
                expectWithinAbsoluteError (processor.apvts.getRawParameterValue ("delay_ms")->load(), -3.25f, 1.0e-3f,
                                           label + ": rejected payload preserves delay");
            }

            processor.setStateInformation (baseline.getData(), (int) baseline.getSize());
            expectWithinAbsoluteError (processor.apvts.getRawParameterValue ("v2_manual_phase_deg")->load(), 42.5f, 1.0e-3f,
                                       label + ": valid restore recovers phase");
            expectWithinAbsoluteError (processor.apvts.getRawParameterValue ("delay_ms")->load(), -3.25f, 1.0e-3f,
                                       label + ": valid restore recovers delay");
            expect (processor.getProView(), label + ": valid restore recovers uiViewMode");
        };

        // 1. Truncated / empty / random bytes / wrong root tag / unknown stateVersion
        expectSafeAndRecover ({}, true, "empty payload");
        auto truncated = baseline;
        truncated.setSize (juce::jmax ((size_t) 1, baseline.getSize() / 2), false);
        expectSafeAndRecover (truncated, true, "truncated binary");

        juce::MemoryBlock garbage (256);
        std::mt19937 rng (0x20261215u);
        for (size_t i = 0; i < garbage.getSize(); ++i)
            garbage[i] = static_cast<char> (rng() & 0xffu);
        expectSafeAndRecover (garbage, true, "random garbage bytes");

        expectSafeAndRecover (encode (juce::ValueTree ("WRONG_ROOT")), true, "wrong XML root");

        {
            auto future = decode (baseline);
            future.setProperty ("stateVersion", 99, nullptr);
            expectSafeAndRecover (encode (future), true, "unknown stateVersion 99");
        }
        {
            auto badVersion = decode (baseline);
            badVersion.setProperty ("stateVersion", "nan", nullptr);
            expectSafeAndRecover (encode (badVersion), true, "non-numeric stateVersion");
        }

        // 2. Non-finite and out-of-range values inside known parameters and UI preferences
        for (const auto& token : { juce::String ("nan"), juce::String ("inf"), juce::String ("-inf"), juce::String ("abc") })
        {
            auto root = decode (baseline);
            setParamProp (root, "v2_threshold_db", token);
            setParamProp (root, "v2_manual_phase_deg", token);
            setParamProp (root, "delay_ms", token);
            setParamProp (root, "allpass_freq", token);
            root.setProperty ("uiScale", token, nullptr);
            root.setProperty ("compareSlot0DelayMs", token, nullptr);
            expectSafeAndRecover (encode (root), false, "malformed token " + token);
        }

        {
            auto root = decode (baseline);
            setParamProp (root, "v2_threshold_db", 999.0);
            setParamProp (root, "v2_manual_phase_deg", -9999.0);
            setParamProp (root, "delay_ms", 500.0);
            setParamProp (root, "allpass_freq", 0.01);
            root.setProperty ("uiScale", 42.0, nullptr);
            expectSafeAndRecover (encode (root), false, "out-of-range numeric values");
        }

        processor.releaseResources();
    }
};

static MalformedStateTests malformedStateTests;
