#include "TestCommon.h"

#include "ui/DynamicWorkspaceHelpers.h"

namespace
{
    DynamicRuntimeSnapshot newMapSnapshot()
    {
        DynamicRuntimeSnapshot snapshot;
        snapshot.source = DynamicMapSource::NewDynamicStateMap;
        snapshot.mapValid = true;
        snapshot.stateCount = 1;
        snapshot.sidechainPresent = true;
        return snapshot;
    }

    void prepareProcessor (KickLockAudioProcessor& processor, bool sidechain,
                           int blockSize)
    {
        processor.enableAllBuses();
        processor.setRateAndBufferSizeDetails (kSampleRate, blockSize);
        processor.prepareToPlay (kSampleRate, blockSize);
        if (! sidechain)
        {
            const bool configured = processor.setChannelLayoutOfBus (
                true, 1, juce::AudioChannelSet::disabled());
            jassert (configured);
            juce::ignoreUnused (configured);
        }
    }


}

class DynamicInputStatusTests : public juce::UnitTest
{
public:
    DynamicInputStatusTests() : juce::UnitTest ("DynamicInputStatus", "0.4.0") {}

    void runTest() override
    {
        beginTest ("Fixed input-status values are stable and exhaustive");
        expectEquals ((int) DynamicInputStatus::NoSidechain, 0);
        expectEquals ((int) DynamicInputStatus::WaitingForKick, 1);
        expectEquals ((int) DynamicInputStatus::WaitingForBass, 2);
        expectEquals ((int) DynamicInputStatus::SignalTooLow, 3);
        expectEquals ((int) DynamicInputStatus::Active, 4);
        for (const auto status : { DynamicInputStatus::NoSidechain,
                                   DynamicInputStatus::WaitingForKick,
                                   DynamicInputStatus::WaitingForBass,
                                   DynamicInputStatus::SignalTooLow,
                                   DynamicInputStatus::Active })
            expect (isValidDynamicInputStatus (status));
        expect (! isValidDynamicInputStatus (static_cast<DynamicInputStatus> (255)));

        beginTest ("Held activity keeps normal kick gaps active, then expires");
        {
            SignalActivityTracker tracker;
            tracker.prepare (kSampleRate, 1500.0f, 1.0e-3f);
            constexpr int block = 512;
            for (int beat = 0; beat < 3; ++beat)
            {
                tracker.pushBlock (0.3f, block);
                for (int i = 0; i < (int) (kSampleRate * 0.8 / block); ++i)
                {
                    tracker.pushBlock (0.0f, block);
                    expect (tracker.isActive(), "a normal 800 ms gap must stay held");
                }
            }

            for (int i = 0; i < (int) (kSampleRate * 1.6 / block); ++i)
                tracker.pushBlock (0.0f, block);
            expect (! tracker.isActive(), "activity must expire after the 1.5 s hold");
        }

        beginTest ("Bus support accepts symmetric main layouts and optional sidechain layouts");
        {
            KickLockAudioProcessor processor;
            processor.enableAllBuses();
            for (const auto sidechain : { juce::AudioChannelSet::disabled(),
                                          juce::AudioChannelSet::mono(),
                                          juce::AudioChannelSet::stereo() })
            {
                for (const auto main : { juce::AudioChannelSet::mono(),
                                         juce::AudioChannelSet::stereo() })
                {
                    auto layout = processor.getBusesLayout();
                    layout.inputBuses.set (0, main);
                    layout.outputBuses.set (0, main);
                    layout.inputBuses.set (1, sidechain);
                    expect (processor.isBusesLayoutSupported (layout));
                }
            }

            auto asymmetric = processor.getBusesLayout();
            asymmetric.inputBuses.set (0, juce::AudioChannelSet::mono());
            asymmetric.outputBuses.set (0, juce::AudioChannelSet::stereo());
            asymmetric.inputBuses.set (1, juce::AudioChannelSet::disabled());
            expect (! processor.isBusesLayoutSupported (asymmetric));
            asymmetric.inputBuses.set (0, juce::AudioChannelSet::stereo());
            asymmetric.outputBuses.set (0, juce::AudioChannelSet::mono());
            expect (! processor.isBusesLayoutSupported (asymmetric));
        }

        beginTest ("Workspace status follows the 0.4.0 priority contract");
        {
            auto snapshot = newMapSnapshot();
            snapshot.inputStatus = DynamicInputStatus::NoSidechain;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("NO SIDECHAIN"));
            snapshot.inputStatus = DynamicInputStatus::WaitingForKick;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("WAITING FOR KICK"));
            snapshot.inputStatus = DynamicInputStatus::WaitingForBass;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("WAITING FOR BASS"));
            snapshot.inputStatus = DynamicInputStatus::SignalTooLow;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("SIGNAL TOO LOW"));

            snapshot.inputStatus = DynamicInputStatus::Active;
            snapshot.holdActive = true;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("HOLD"));
            snapshot.holdActive = false;
            snapshot.activeBranchKind = DynamicSelectorBranchKind::State;
            snapshot.activeSemanticStateId = 1;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("ACTIVE STATE"));
            snapshot.bypassActive = true;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("BYPASSED"));
            snapshot.source = DynamicMapSource::None;
            expectEquals (dynamicWorkspaceRuntimeStatus (snapshot), juce::String ("NO MAP"));
        }
    }
};

static DynamicInputStatusTests dynamicInputStatusTests;
