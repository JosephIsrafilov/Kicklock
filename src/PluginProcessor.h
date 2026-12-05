#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "util/ScopeFifo.h"
#include "util/SpectrumFifo.h"
#include "util/RawCaptureBuffer.h"
#include "util/HitCaptureBuffer.h"
#include "util/LearnHitQueue.h"
#include "util/NoteMapUpdateQueue.h"
#include "util/DynamicStateMapUpdateQueue.h"
#include "dsp/CorrelationMeter.h"
#include "dsp/RealtimeMultiBandMeter.h"
#include "dsp/FractionalDelayLine.h"
#include "dsp/AllpassPhaseRotator.h"
#include "dsp/AlignmentAnalyzer.h"
#include "dsp/AnalyzeState.h"
#include "dsp/LearnState.h"
#include "dsp/TransientDetector.h"
#include "dsp/SignalActivityTracker.h"
#include "dsp/PitchTracker.h"
#include "dsp/PhaseFixEngine.h"
#include "dsp/MultibandPhaseCore.h"
#include "dsp/NotePhaseMap.h"
#include "dsp/DynamicRuntimeSelector.h"
#include "dsp/DynamicStateMap.h"
#include "dsp/DynamicStateSerialization.h"
#include "dsp/DynamicStateEditTransaction.h"
#include "dsp/DynamicRecentUnknownEvents.h"
#include "dsp/DynamicMapSourceResolver.h"
#include "dsp/DynamicProductionRuntime.h"
#include "dsp/TransientPunchMeter.h"
#include "dsp/DynamicStateMeasurements.h"
#include "dsp/DynamicMeasurementScorer.h"
#include "dsp/DynamicVerifiedAggregation.h"
#include "dsp/DynamicRuntimeSnapshot.h"
#include "util/DynamicMeasurementResultQueue.h"
#include "util/DynamicSnapshotPublisher.h"
#include "ui/ScopeVisuals.h"
#include "ui/UiFormatters.h"

#include "dsp/v2/ScopeFrame.h"
namespace kicklock::v2 { class ProcessorChain; }

class KickLockAudioProcessor : public juce::AudioProcessor,
                               private juce::AudioProcessorValueTreeState::Listener,
                               private juce::Timer
{
public:
    static constexpr int cooperativeTeardownBoundMs = 3000;

    struct CallbackPauseControlForTesting
    {
        void pause();
        void release();
        bool waitUntilEntered (int timeoutMs);

    private:
        std::mutex mutex;
        std::condition_variable condition;
        bool paused = false;
        bool entered = false;

        friend class KickLockAudioProcessor;
    };

    struct LearnWorkerPauseControlForTesting
    {
        void pause (LearnState state, bool ignoreCancellation);
        void release();
        bool waitUntilEntered (int timeoutMs);

    private:
        std::mutex mutex;
        std::condition_variable condition;
        LearnState pausedState = LearnState::Idle;
        bool ignoreCancellation = false;
        bool entered = false;

        friend class KickLockAudioProcessor;
    };

    KickLockAudioProcessor();
    ~KickLockAudioProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBassProcessingNeutral() const noexcept;
    // True whenever a sidechain bus is present, enabled, and has channels —
    // independent of whether processBlock() or processBlockBypassed() is the
    // one calling it, so the "sidechain routed" UI state never depends on
    // host bypass state.
    bool isSidechainBusActive (const juce::AudioBuffer<float>& sidechainBuffer) const noexcept;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    juce::UndoManager parameterUndo;
public:
    juce::AudioProcessorValueTreeState apvts;
    juce::UndoManager& getUndoManager() noexcept { return parameterUndo; }
    bool undo();
    bool redo();
    juce::AudioProcessorParameter* getBypassParameter() const override;
    void applyFactoryPreset(int index);
    void triggerAutoAlignOnce() noexcept;
    bool readScopeFrame(kicklock::v2::ScopeFrame& frame) noexcept;
    int getV2LatencySamples() const noexcept;
    void syncV2HostLatency();
    bool getLightTheme() const noexcept { return lightTheme.load(); }
    void setLightTheme(bool value) noexcept { lightTheme.store(value); }
    float getUiScale() const noexcept { return uiScale.load(); }
    void setUiScale(float scale) noexcept;
    bool getNegativeVZoom() const noexcept { return negativeVZoom.load(); }
    void setNegativeVZoom(bool value) noexcept { negativeVZoom.store(value); }
    bool getShowGhost() const noexcept { return showGhost.load(); }
    void setShowGhost(bool value) noexcept { showGhost.store(value); }
    bool getShowSum() const noexcept { return showSum.load(); }
    void setShowSum(bool value) noexcept { showSum.store(value); }
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    std::atomic<float> correlationPercent { 0.0f };
    std::atomic<float> realtimeCorrelation { 0.0f };
    std::atomic<float> realtimeLowBandMatchPercent { 0.0f };
    std::atomic<float> dryInputMatchPercent { 0.0f };
    std::atomic<float> processedMatchPercent { 0.0f };

    // Live multi-band phase-match read-outs (P5/P8), updated per block from the
    // realtime meter over the currently-monitored (dry or processed) low end.
    // liveMatchValid is false while the meter has nothing meaningful to
    // measure (no sidechain or silence), so the UI can show "no signal"
    // instead of a misleading neutral 50%.
    std::atomic<bool> liveMatchValid { false };
    std::atomic<float> liveMultiBandMatchPercent { 50.0f };  // low-end-weighted overall
    std::atomic<float> liveLowEndMatchPercent { 50.0f };     // SUB + LOW only
    std::atomic<float> liveBroadbandMatchPercent { 50.0f };  // even 20 Hz-500 Hz blend

    // Live sub/low-end loss in dB versus the best achievable alignment (see
    // SubLossMeter.h) — the same SUB+LOW relationship as liveLowEndMatchPercent,
    // reframed as an honest "how many dB you're throwing away" headline instead
    // of an abstract percentage.
    std::atomic<float> liveLowEndSubLossDb { 0.0f };
    std::array<std::atomic<float>, PhaseBands::numBands> liveBandMatchPercent {};

    // P3: one-shot seed flag for the UI-value EMAs so the first real reading is
    // taken verbatim and later readings blend, without snapping when a value
    // passes through 50%.
    std::atomic<bool> uiSmoothingInitialized { false };

    // Detected bass fundamental (Hz, 0 = not tracking), published every block
    // for the UI readout. When the Pitch Follow parameter is on and the phase
    // filter is enabled, the allpass centre frequency follows this value so
    // the phase correction stays on the note as the bassline moves — the
    // dynamic behaviour a static filter setup can't provide.
    std::atomic<float> trackedBassHz { 0.0f };
    std::atomic<bool> dynamicFallbackActive { false };
    std::atomic<bool> dynamicMapStale { false };
    std::atomic<int> activeMidiNote { -1 };

    std::atomic<float> latestAnalyzedBeforePercent { 50.0f };
    std::atomic<float> latestAnalyzedAfterPercent { 50.0f };
    std::atomic<float> latestVerifiedAfterPercent { -1.0f };
    std::atomic<float> latestVerificationDeltaPercent { 0.0f };
    std::atomic<float> latestFixConfidence { 0.0f };
    ScopeFifo scopeFifo;
    SpectrumFifo spectrumFifo;
    juce::dsp::DelayLine<float> spectrumSidechainDelay;
    ScopeFifo rawScopeFifo;

    // UI sets this when the Spectrum view is visible so the audio thread can
    // skip full-rate spectrum FIFO traffic (and the dual FFT) the rest of the time.
    void setSpectrumCaptureEnabled (bool enabled) noexcept
    {
        spectrumCaptureEnabled.store (enabled, std::memory_order_relaxed);
    }

    // Synchronous analysis. Snapshots the raw capture, runs the offline
    // PhaseFixEngine search, and publishes the result. Message-thread callers
    // (and the unit tests) can use this directly; it can also be called from a
    // background worker via beginBackgroundAnalyze().
    PhaseFixResult analyzeFix();

    // Non-blocking analysis for the UI. Snapshots on the message thread, then
    // runs the heavy search on a background worker so the click returns
    // immediately and audio never sees the grid search. Poll getAnalyzeState()
    // for the result. Returns false if an analysis is already in flight.
    bool beginBackgroundAnalyze();
    AnalyzeState getAnalyzeState() const noexcept { return analyzeState.load (std::memory_order_acquire); }
    void acknowledgeAnalyzeState() noexcept;

    bool applyLatestFix();
    bool revertLatestFix();
    bool beginLearn();
    bool stopLearn();
    void cancelLearn();
    LearnState getLearnState() const noexcept;
    LearnProgressSnapshot getLearnProgress() const;
    LearnFinalizeResult getPendingLearnResult() const;
    bool hasPendingLearnResult() const noexcept;
    bool canApplyLatestLearnResult() const;
    juce::String getLearnApplyBlockedReason() const;

    // Coherent message-thread read of the pending New Dynamic Learn result.
    // This is preview data only; it never reflects the audible runtime map.
    struct PendingDynamicLearnPreviewForUi
    {
        uint64_t sessionId = 0;
        bool valid = false;
        bool applyAvailable = false;
        bool applyBlocked = false;
        juce::String applyBlockedReason;
        DynamicStateMap map = makeEmptyDynamicStateMap();
        std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> predicted {};
    };
    PendingDynamicLearnPreviewForUi getPendingDynamicLearnPreviewForUi() const;

    // DynamicSnapshotPublisher has one production reader: the editor's message
    // thread. Concurrent readers are unsupported; test accessors use this path.
    DynamicRuntimeSnapshot getDynamicRuntimeSnapshotForUi() const noexcept
    {
        return dynamicSnapshotPublisher.read();
    }

    // ---- Phase 12: per-state edit transaction API (message thread only) ----
    // Targets a single stableStateId within the currently-applied New
    // DynamicStateMap. Never mutates by slot. Copies the applied map, runs the
    // matching pure DynamicStateEditTransaction.h function, and on success
    // publishes atomically through the same lock sequence and SPSC queue
    // Apply already uses (see applyLatestLearnResult()); on failure the
    // applied map is left completely untouched and a specific rejection
    // reason is returned - never a silent no-op.
    enum class DynamicStateEditKind : uint8_t
    {
        SetManualTrim = 0,
        ResetManualTrim,
        ResetToLearned,
        ResetToGlobal,
        SetEnabled,
        SetBypassed,
        PromoteToManual,
        RemoveManualState,
        CreateManualState
    };

    struct DynamicStateEditRequest
    {
        DynamicStateEditKind kind = DynamicStateEditKind::SetManualTrim;
        uint64_t stableStateId = 0; // ignored for CreateManualState
        DynamicManualTrim trim;
        bool boolValue = false;    // SetEnabled/SetBypassed
        DynamicManualStateCreationRequest creation;
    };

    struct DynamicStateEditOutcome
    {
        bool success = false;
        DynamicStateEditRejectionReason reason = DynamicStateEditRejectionReason::None;
        // Echoes request.stableStateId, or the newly-allocated id for
        // CreateManualState on success.
        uint64_t stableStateId = 0;
    };

    DynamicStateEditOutcome applyDynamicStateEdit (const DynamicStateEditRequest& request);

    // ---- Phase 12: Focus (Section 13) ----
    // Selects which stableStateId the focused-scope trace below tracks. Does
    // not change runtime selection/audio in any way - purely gates which
    // State's already-happening measurement captures get mirrored to the UI.
    void setFocusedStableStateId (uint64_t stableStateId) noexcept
    {
        focusedStableStateId.store (stableStateId, std::memory_order_relaxed);
    }
    uint64_t getFocusedStableStateId() const noexcept
    {
        return focusedStableStateId.load (std::memory_order_relaxed);
    }

    struct DynamicFocusedTraceForUi
    {
        bool available = false;
        uint64_t stableStateId = 0;
        uint64_t mapGeneration = 0;
        DynamicSelectorBranchKind branchKind = DynamicSelectorBranchKind::Global;
        double sampleRate = 0.0;
        int windowSamples = 0;
        std::vector<float> beforeBass;
        std::vector<float> beforeKick;
        std::vector<float> afterBass;
        std::vector<float> afterKick;
    };

    // Message-thread only. Drains every trace queued since the last call and
    // returns the newest one that still belongs to the currently-focused
    // State (a focus change mid-flight correctly discards traces for the
    // previous selection rather than presenting them as if current).
    // available=false when nothing new arrived for the focused State this
    // call - never a fabricated or reused-stale waveform.
    DynamicFocusedTraceForUi drainFocusedTraceForUi()
    {
        DynamicFocusedTraceForUi result;
        const uint64_t focusedId = focusedStableStateId.load (std::memory_order_relaxed);
        DynamicRuntimeMeasurementCaptureResult drained;
        while (dynamicFocusedTraceQueue.pop (drained))
        {
            if (! drained.valid || drained.stableStateId != focusedId)
                continue;
            result.available = true;
            result.stableStateId = drained.stableStateId;
            result.mapGeneration = drained.mapGeneration;
            result.branchKind = drained.branchKind;
            result.sampleRate = drained.sampleRate;
            result.windowSamples = drained.windowSamples;
            result.beforeBass = drained.beforeBass;
            result.beforeKick = drained.beforeKick;
            result.afterBass = drained.afterBass;
            result.afterKick = drained.afterKick;
        }
        return result;
    }

    // ---- Phase 12, Section 15: Recent Unknown Events (message thread only) ----
    // Drains the SPSC queue fed by drainRecentUnknownEvents() (audio thread)
    // into recentUnknownLog. Call periodically (e.g. from the editor timer).
    void drainRecentUnknownEventsForUi()
    {
        DynamicRecentUnknownRawEvent event;
        while (recentUnknownQueue.pop (event))
            recentUnknownLog.ingest (event);
    }
    int getRecentUnknownClusterCount() const noexcept { return recentUnknownLog.getClusterCount(); }
    DynamicRecentUnknownCluster getRecentUnknownCluster (int index) const noexcept
    {
        return recentUnknownLog.getCluster (index);
    }
    uint64_t getRecentUnknownOverflowCount() const noexcept { return recentUnknownLog.getOverflowCount(); }

    // "Ignore / Use Global": discards one cluster without creating a State.
    bool ignoreRecentUnknownCluster (uint64_t eventId)
    {
        return recentUnknownLog.removeCluster (eventId);
    }
    void clearRecentUnknownEvents() { recentUnknownLog.clear(); }

    // Creates a new persistent Manual State from a repeatable Unknown
    // cluster (mission Scenario J). Requires the New Dynamic map to be
    // applied; delegates evidence/capacity/fingerprint validation entirely
    // to DynamicStateEditTransaction::createManualState via
    // applyDynamicStateEdit(). On success, consumes (removes) the cluster so
    // one Unknown occurrence can never be created twice.
    DynamicStateEditOutcome createManualStateFromRecentUnknown (uint64_t eventId)
    {
        for (int i = 0; i < recentUnknownLog.getClusterCount(); ++i)
        {
            const auto cluster = recentUnknownLog.getCluster (i);
            if (cluster.eventId != eventId)
                continue;

            DynamicStateEditRequest request;
            request.kind = DynamicStateEditKind::CreateManualState;
            request.creation.fingerprint = cluster.prototype;
            request.creation.hitCount = cluster.repeatCount;
            request.creation.evidence = DynamicStateEvidence::Candidate;
            const auto outcome = applyDynamicStateEdit (request);
            if (outcome.success)
                recentUnknownLog.removeCluster (eventId);
            return outcome;
        }
        DynamicStateEditOutcome outcome;
        outcome.reason = DynamicStateEditRejectionReason::StateNotFound;
        return outcome;
    }

    bool applyLatestLearnResult();
    bool discardLatestLearnResult();
    bool clearLearnedDynamicData();
    bool clearNoteMap();

    // Message-thread read of a single State by id from the currently-applied
    // map, for the Inspector. Returns a default-constructed (unoccupied)
    // DynamicState if the source isn't the New map or the id isn't found.
    DynamicState getDynamicStateForUi (uint64_t stableStateId) const;
    bool hasValidNoteMap() const noexcept;
    bool hasLearnedDynamicData() const noexcept;
    NotePhaseMapSnapshot getNoteMapSnapshot() const;
    bool hasRevertSnapshot() const noexcept { return revertSnapshotValid.load (std::memory_order_acquire); }
    void selectCompareSlot (int slotIndex);
    void copyActiveCompareSlotToOther();
    int getActiveCompareSlot() const noexcept { return activeCompareSlot.load (std::memory_order_acquire); }
    PhaseFixResult getLatestFixResult() const;
    int getScopeDecimationFactor() const noexcept;
    bool hasSidechainReference() const noexcept;
    bool isTempoAvailable() const noexcept;
    float getLatestBpm() const noexcept;
    float getBassSignalRms() const noexcept;
    float getKickSignalRms() const noexcept;
    // Non-const: the editor's oscilloscope drains the capture's progressive
    // sweep stream (a ReVision-style per-hit redraw feed) on the UI thread.
    HitCaptureBuffer& getTriggeredHitCapture() noexcept { return hitCapture; }
    const HitCaptureBuffer& getTriggeredHitCapture() const noexcept { return hitCapture; }

    // Kick-punch transient integrity meter. Reads live from the processed
    // bass/kick low end so it moves the instant Delay/Polarity/Phase Filter
    // change. The reference feature stores a snapshot for before/after A/B.
    float getTransientPunchDb() const noexcept { return transientPunchMeter.getPunchDb(); }
    bool isTransientPunchValid() const noexcept { return transientPunchMeter.isValid(); }
    // Per-hit finalized low-end peaks: kick-alone vs combined (kick+bass). Real,
    // stable inputs for the transient-health bars (updated once per kick, so
    // they don't jitter per block).
    float getTransientKickPeak() const noexcept { return transientPunchMeter.getKickPunch(); }
    float getTransientSumPeak() const noexcept { return transientPunchMeter.getSumPunch(); }
    void setTransientPunchReference() noexcept
    {
        transientPunchReferenceDb.store (transientPunchMeter.getPunchDb(), std::memory_order_release);
        transientPunchReferenceSet.store (true, std::memory_order_release);
    }
    void clearTransientPunchReference() noexcept
    {
        transientPunchReferenceSet.store (false, std::memory_order_release);
    }
    bool isTransientPunchReferenceSet() const noexcept { return transientPunchReferenceSet.load (std::memory_order_acquire); }
    float getTransientPunchReferenceDb() const noexcept { return transientPunchReferenceDb.load (std::memory_order_acquire); }

    // Musically-aware activity flags for P3 status. These hold "active" for a
    // window after the last transient/level crossing, so a normal beat does not
    // flicker to SIGNAL TOO LOW in the gaps between kicks. Read on the UI thread.
    bool isKickActive() const noexcept { return kickActiveHeld.load(); }
    bool isBassActive() const noexcept { return bassActiveHeld.load(); }
    bool isAnalysisSignalUsable() const noexcept { return analysisSignalUsable.load(); }
    bool hasEnoughMaterialForAnalysis() const noexcept { return analysisMaterialReady.load(); }
    void setLatestFixResultForTesting (const PhaseFixResult&);
    void setPendingLearnResultForTesting (const LearnFinalizeResult&, const LearnSessionContext&);
    // Test-only hook: exercises the rollback-bundle capture in isolation from the
    // async Analyze worker (mirrors setLatestFixResultForTesting).
    void ensureRevertBundleCapturedForTesting() { ensureRevertBundleCaptured(); }
    void requestAutoAlign();

    // Phase 2 Learn-transport diagnostics (read by the worker/UI in later
    // phases). All are approximate lifetime counters, safe to read from any
    // thread.
    int getLearnAcceptedHits()    const noexcept { return learnHitQueue.getAcceptedHitCount(); }
    int getLearnIgnoredOverlaps() const noexcept { return learnHitQueue.getIgnoredOverlapCount(); }
    int getLearnDroppedHits()     const noexcept { return learnHitQueue.getDroppedHitCount(); }
    int getPendingMapUpdates()    const noexcept { return noteMapUpdateQueue.getPendingUpdateCount(); }
    int getDroppedMapUpdates()    const noexcept { return noteMapUpdateQueue.getDroppedUpdateCount(); }

    // Test-only hooks for the RT-safe transport (no Learn state machine exists
    // yet). setLearnActiveForTesting flips the capture gate; the map helpers
    // simulate the message-thread publish and read the audio-owned active map.
    void setLearnActiveForTesting (bool active) noexcept
    {
        learnActive.store (active, std::memory_order_release);
    }
    bool publishNoteMapForTesting (const NotePhaseMapSnapshot& snapshot) noexcept
    {
        {
            const std::lock_guard<std::mutex> lock (mapMutex);
            messageOwnedNoteMap = snapshot;
        }
        return noteMapUpdateQueue.push (snapshot);
    }
    const NotePhaseMapSnapshot& getActiveNoteMapForTesting() const noexcept
    {
        return activeNoteMap;
    }
    int getDynamicLastMidiForTesting() const noexcept { return dynamicNoteState.lastMidi; }

    // ---- Phase 7 New DynamicStateMap runtime test hooks (not UI behavior) ----
    // Simulates the message-thread publish and reads the audio-owned active map.
    // The audio thread never locks mapMutex; publication uses the RT-safe SPSC
    // queue, and messageOwnedDynamicStateMap remains available for retry.
    bool publishDynamicStateMapForTesting (const DynamicStateMap& map) noexcept
    {
        {
            const std::lock_guard<std::mutex> lock (mapMutex);
            messageOwnedDynamicStateMap = map;
        }
        return dynamicMapUpdateQueue.push (map);
    }
    const DynamicStateMap& getActiveDynamicStateMapForTesting() const noexcept
    {
        return activeDynamicStateMap;
    }
    DynamicStateMap getMessageOwnedDynamicStateMapForTesting() const
    {
        const std::lock_guard<std::mutex> lock (mapMutex);
        return messageOwnedDynamicStateMap;
    }
    DynamicMapSource getActiveDynamicMapSourceForTesting() const noexcept
    {
        return activeDynamicMapSource.load (std::memory_order_acquire);
    }
    uint64_t getDynamicSelectedStableStateIdForTesting() const noexcept
    {
        return dynamicRuntime.getSelectedStableStateId();
    }
    DynamicSelectorDiagnostics getDynamicSelectorDiagnosticsForTesting() const noexcept
    {
        return dynamicRuntime.getSelectorDiagnostics();
    }
    DynamicProductionDiagnostics getDynamicProductionDiagnosticsForTesting() const noexcept
    {
        return dynamicRuntime.getDiagnostics();
    }
    bool getDynamicServiceBindingValidForTesting() const noexcept
    {
        return dynamicRuntime.getServiceBindingValid();
    }

    // ---- Phase 9 measurement test hooks (not UI behavior) ----
    DynamicRuntimeSnapshot getDynamicRuntimeSnapshotForTesting() const noexcept
    {
        return getDynamicRuntimeSnapshotForUi();
    }
    DynamicMeasurementSummary getDynamicPredictedMeasurementForTesting (uint64_t stableStateId) const noexcept
    {
        const auto snapshot = getDynamicRuntimeSnapshotForUi();
        for (const auto& card : snapshot.states)
            if (card.occupied && card.stableStateId == stableStateId)
                return card.predicted;
        return makeUnavailableDynamicMeasurementSummary();
    }
    DynamicMeasurementSummary getDynamicVerifiedMeasurementForTesting (uint64_t stableStateId) const noexcept
    {
        const auto snapshot = getDynamicRuntimeSnapshotForUi();
        for (const auto& card : snapshot.states)
            if (card.occupied && card.stableStateId == stableStateId)
                return card.verified;
        return makeUnavailableDynamicMeasurementSummary();
    }
    struct DynamicMeasurementDiagnosticsForTesting
    {
        uint64_t captureExhaustedCount = 0;
        uint64_t captureDroppedForTransportCount = 0;
        uint64_t captureQueueDroppedCount = 0;
        uint64_t scoreQueueDroppedCount = 0;
    };
    DynamicMeasurementDiagnosticsForTesting getDynamicMeasurementDiagnosticsForTesting() const noexcept
    {
        DynamicMeasurementDiagnosticsForTesting out;
        out.captureExhaustedCount = dynamicRuntime.getMeasurementCaptureExhaustedCount();
        out.captureDroppedForTransportCount = dynamicRuntime.getMeasurementCaptureDroppedForTransportCount();
        out.captureQueueDroppedCount = (uint64_t) dynamicMeasurementCaptureQueue.getDroppedCount();
        out.scoreQueueDroppedCount = (uint64_t) dynamicMeasurementScoreQueue.getDroppedCount();
        return out;
    }
    NotePhaseMapSnapshot getMessageOwnedNoteMapForTesting() const;
    uint64_t getLearnSessionIdForTesting() const noexcept
    {
        return activeLearnSessionId.load (std::memory_order_acquire);
    }
    bool serviceMapPublicationRetryForTesting();
    void requestMapPublicationForTesting (const NotePhaseMapSnapshot& map) { requestMapPublication (map); }
    bool isMapPublicationRetryScheduledForTesting() noexcept { return isTimerRunning(); }
    void setMapPublicationRetryObserverForTesting (std::shared_ptr<std::atomic<int>> observer)
    {
        mapPublicationRetryObserver = std::move (observer);
    }
    void setResolvedLearnStateForTesting (LearnState state);
    std::shared_ptr<CallbackPauseControlForTesting> getMapTimerCallbackPauseControlForTesting() const noexcept
    {
        return mapTimerCallbackPauseControlForTesting;
    }
    std::shared_ptr<LearnWorkerPauseControlForTesting> getLearnWorkerPauseControlForTesting() const noexcept
    {
        return learnWorkerPauseControlForTesting;
    }
    void setLearnWorkerPauseStateForTesting (LearnState state, bool ignoreCancellation = false)
    {
        learnWorkerPauseControlForTesting->pause (state, ignoreCancellation);
    }

private:
    class AutoAlignEngine;
    class LearnWorker;
    class DynamicMeasurementWorker;

    std::unique_ptr<kicklock::v2::ProcessorChain> v2Chain;
    std::atomic<float> uiScale {1};
    std::atomic<bool> lightTheme {false}, negativeVZoom {false}, showGhost {true}, showSum {false};
    void processV2Block(juce::AudioBuffer<float>& buffer, bool bypassed);
    void processLegacyBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&);
    void processLegacyBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&);

    struct ParameterSnapshot
    {
        float delayMs = 0.0f;
        bool polarityInvert = false;
        bool phaseFilterEnabled = false;
        float phaseFilterFreqHz = 50.0f;
        float phaseFilterQ = 0.7f;
        int phaseFilterStageIndex = 0;
        bool crossoverEnabled = false;
        float crossoverFreqHz = 150.0f;
        int delayInterpolationIndex = 0;
        bool pitchTrack = false;
        int correctionModeIndex = 0;
        float dynamicStrength = 1.0f;
        std::array<float, 19> v2Values {};
    };

    // Rollback storage for every operation that can change the audible state
    // (Analyze/Apply today; Learn/Apply-Learn later). Captured once by
    // ensureRevertBundleCaptured() before the first such operation and consumed
    // by Revert, so repeated Analyze/Apply cycles never move the rollback point.
    //
    // Validity is intentionally NOT stored in this struct: the atomic
    // revertSnapshotValid (below) is the single cross-thread validity gate.
    // This storage is only ever read or written on the message thread, so it
    // needs no synchronization of its own.
    struct RevertBundle
    {
        ParameterSnapshot parameters;
        NotePhaseMapSnapshot noteMap;
        DynamicStateMap dynamicStateMap;
        std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> dynamicPredictedMeasurements {};
    };

    std::atomic<float>* delayMsParam = nullptr;
    std::atomic<float>* delayMsLegacyParam = nullptr;
    std::atomic<float>* delayInterpParam = nullptr;
    std::atomic<float>* polarityInvertParam = nullptr;
    std::atomic<float>* polarityInvertLegacyParam = nullptr;
    std::atomic<float>* phaseFilterEnabledParam = nullptr;
    std::atomic<float>* phaseFilterEnabledLegacyParam = nullptr;
    std::atomic<float>* rotatorFreqParam = nullptr;
    std::atomic<float>* rotatorFreqLegacyParam = nullptr;
    std::atomic<float>* rotatorQParam = nullptr;
    std::atomic<float>* rotatorStagesParam = nullptr;
    std::atomic<float>* crossoverFreqParam = nullptr;
    std::atomic<float>* crossoverEnableParamRaw = nullptr;
    std::atomic<float>* pitchTrackParam = nullptr;
    std::atomic<float>* correctionModeParam = nullptr;
    std::atomic<float>* dynamicStrengthParam = nullptr;


    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void timerCallback() override;
    void markRestoredParameterSources (bool hasDelayMs,
                                       bool hasLegacyDelayMs,
                                       bool hasPolarityInvert,
                                       bool hasLegacyPolarityInvert,
                                       bool hasAllpassEnable,
                                       bool hasLegacyPhaseFilterEnabled,
                                       bool hasAllpassFreq,
                                       bool hasLegacyRotatorFreq) noexcept;
    float getEffectiveDelayMs() const noexcept;
    bool getEffectivePolarityInvert() const noexcept;
    bool getEffectivePhaseFilterEnabled() const noexcept;
    float getEffectiveAllpassFreqHz() const noexcept;

    std::atomic<uint32_t> parameterChangeCounter { 1 };
    std::atomic<uint32_t> delayCanonicalChange { 1 };
    std::atomic<uint32_t> delayLegacyChange { 0 };
    std::atomic<uint32_t> polarityCanonicalChange { 1 };
    std::atomic<uint32_t> polarityLegacyChange { 0 };
    std::atomic<uint32_t> phaseCanonicalChange { 1 };
    std::atomic<uint32_t> phaseLegacyChange { 0 };
    std::atomic<uint32_t> allpassFreqCanonicalChange { 1 };
    std::atomic<uint32_t> allpassFreqLegacyChange { 0 };

    MultibandPhaseCore multibandCore;
    TransientPunchMeter transientPunchMeter;
    std::atomic<float> transientPunchReferenceDb { 0.0f };
    std::atomic<bool> transientPunchReferenceSet { false };
    std::unique_ptr<AutoAlignEngine> autoAlignEngine;
    juce::AudioBuffer<float> sidechainMonoScratch;

    // Live phase-match meters (P5). Multi-band across 20 Hz-500 Hz, low-end
    // weighted, so the kick click can't swing the reading. dry reads the raw
    // pre-processing relationship; processed reads the post-correction one. Both
    // filter internally, so no separate pre-filter members are needed.
    RealtimeMultiBandMeter dryMultiBandMeter;
    RealtimeMultiBandMeter processedMultiBandMeter;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> processedMeterSidechainDelay;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear> bypassDelay;
    juce::AudioBuffer<float> analysisBuffer;
    juce::dsp::LinkwitzRileyFilter<float> rawBassLowpass;
    juce::dsp::LinkwitzRileyFilter<float> rawKickLowpass;
    juce::dsp::LinkwitzRileyFilter<float> processedBassLowpass;
    juce::dsp::LinkwitzRileyFilter<float> processedKickLowpass;
    juce::dsp::LinkwitzRileyFilter<float> analysisBassCrossoverSim;

    // Rolling capture of raw (pre-processing) mono bass/kick for the Analyze
    // button. Sized in prepareToPlay (~2 s). Written on the audio thread,
    // then copied into a published buffer that the message thread snapshots.
    RawCaptureBuffer rawCapture;
    // Full Learn-session bass/kick timeline (reset on Learn start). Used by
    // offline note segmentation at finalize; not shared with Static Analyze.
    RawCaptureBuffer learnLoopCapture;
    TransientDetector transientDetector;
    HitCaptureBuffer hitCapture;
    PitchTracker pitchTracker;
    PhaseFixResult latestFixResult;
    std::vector<float> lastAnalyzedBassWindow;
    std::vector<float> lastAnalyzedKickWindow;
    // The exact pair used for the offline recommendation.  Apply verification
    // must use this same hit-concatenated material, not a fresh capture or the
    // full rolling buffer.
    float lastAnalyzedCrossoverHz = 150.0f;
    double lastAnalyzedSampleRate = 0.0;
    InterpolationType lastAnalyzedDelayInterpolation = InterpolationType::Linear;
    bool lastAnalyzedCrossoverEnabled = false;
    // revertBundle storage is message-thread-only: it is never touched from
    // prepareToPlay() or the audio thread. revertSnapshotValid is the sole
    // atomic validity gate, so the UI thread (hasRevertSnapshot) and a
    // re-prepare can flip validity without racing the (message-thread) storage.
    RevertBundle revertBundle;
    std::atomic<bool> revertSnapshotValid { false };
    std::array<ParameterSnapshot, 2> compareSlots {};
    bool compareSlotsInitialised = false;
    std::atomic<int> activeCompareSlot { 0 };

    // Phase 2 Learn transport (RT-safe SPSC infrastructure; inert until a later
    // phase sets learnActive). learnHitQueue: audio-thread producer / worker
    // consumer. learnTransientDetector: dedicated Learn trigger detector, kept
    // separate from the scope/punch detector so their states never interfere.
    // noteMapUpdateQueue: message-thread producer / audio-thread consumer.
    // activeNoteMap is owned by the audio thread; nothing reads it for
    // correction in this phase.
    LearnHitQueue learnHitQueue;
    TransientDetector learnTransientDetector;
    RuntimeConflictFingerprintCapture runtimeFingerprintCapture;
    NoteMapUpdateQueue noteMapUpdateQueue;
    NotePhaseMapSnapshot activeNoteMap;

    // Phase 7: New DynamicStateMap production runtime. messageOwnedDynamicStateMap
    // is message-thread-owned (guarded by mapMutex, reused from the legacy map);
    // activeDynamicStateMap is audio-thread-owned and only ever replaced by
    // draining the RT-safe SPSC queue. The audio thread never locks mapMutex.
    DynamicProductionRuntime dynamicRuntime;
    DynamicStateMapUpdateQueue dynamicMapUpdateQueue;
    DynamicStateMap activeDynamicStateMap = makeEmptyDynamicStateMap();
    DynamicStateMap messageOwnedDynamicStateMap = makeEmptyDynamicStateMap();
    std::atomic<DynamicMapSource> activeDynamicMapSource { DynamicMapSource::None };
    int dynamicRuntimeChannels = 2;
    bool dynamicHadUsableInput = false;
    bool lastBlockUsedNewDynamic = false;
    // Internal transport classification for the New runtime (host position is
    // only used to distinguish continuous playback / valid loop wrap / seek /
    // stop-start, never as the scheduler's absolute time base).
    bool dynamicHasLastPlayheadPosition = false;
    int64_t dynamicLastPlayheadEndSample = 0;
    bool dynamicWasPlaying = false;
    juce::AudioBuffer<float> dynamicRawBassMono;
    juce::AudioBuffer<float> dynamicRawKickMono;
    juce::AudioBuffer<float> dynamicRuntimeOutput;

    // Phase 9: measurement queues/aggregation/snapshot. dynamicMeasurementCaptureQueue
    // and dynamicMeasurementScoreQueue are the two bounded audio<->worker SPSC
    // queues (Section 15). dynamicVerifiedAggregation and dynamicSnapshotPublisher
    // are audio-thread-owned; dynamicMeasurementWorker is a dedicated background
    // thread (never the audio thread) that pops captures, scores them with
    // DynamicMeasurementScorer, and pushes results back.
    DynamicMeasurementCaptureQueue dynamicMeasurementCaptureQueue;
    // Persistent scratch reused every drainDynamicMeasurementCaptures() call;
    // sized once in prepareToPlay() so draining never allocates.
    DynamicRuntimeMeasurementCaptureResult dynamicMeasurementDrainScratch;
    DynamicMeasurementScoreQueue dynamicMeasurementScoreQueue;

    // Phase 12: Focused-scope raw-trace hand-off. Reuses the exact same
    // already-settled-gated capture DynamicProductionRuntime hands to
    // drainDynamicMeasurementCaptures() (see that method) - no new audio-
    // thread capture logic, just a second conditional push of the identical
    // value into an identically-prepared queue whenever it belongs to the
    // currently message-thread-selected focused State. focusedStableStateId
    // is written only by the message thread (setFocusedStableStateId) and
    // read only by the audio thread (relaxed load; a one-block-late focus
    // change is harmless, it only gates which State's trace gets a second
    // copy).
    std::atomic<uint64_t> focusedStableStateId { 0 };
    DynamicMeasurementCaptureQueue dynamicFocusedTraceQueue;

    // Phase 12, Section 15: Recent Unknown Events. Audio thread drains
    // DynamicProductionRuntime's same-thread staging ring once per block
    // (drainRecentUnknownEvents()) and pushes each raw event into this SPSC
    // queue; recentUnknownLog is message-thread-only (see
    // DynamicRecentUnknownEvents.h) and is fed exclusively by
    // drainRecentUnknownEventsForUi().
    DynamicBoundedSpscQueue<DynamicRecentUnknownRawEvent> recentUnknownQueue;
    DynamicRecentUnknownEventLog recentUnknownLog;
    DynamicVerifiedAggregation dynamicVerifiedAggregation;
    DynamicSnapshotPublisher dynamicSnapshotPublisher;
    std::unique_ptr<DynamicMeasurementWorker> dynamicMeasurementWorker;
    std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> activeDynamicPredictedMeasurements {};
    int64_t dynamicSnapshotBlockCounter = 0;

    // Predicted-measurement sidecar publication, mirrored on
    // messageOwnedDynamicStateMap / activeDynamicStateMap: the message thread
    // publishes through dynamicPredictedMeasurementQueue (guarded by
    // mapMutex, reused from the map's own lock so both stay coherent under
    // one critical section at the Apply call site); the audio thread drains
    // it at the same block boundary as drainDynamicMapUpdates().
    DynamicBoundedSpscQueue<std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates>>
        dynamicPredictedMeasurementQueue;
    std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> messageOwnedDynamicPredictedMeasurements {};

    std::atomic<bool> learnActive { false };
    std::atomic<LearnState> learnState { LearnState::Idle };
    std::atomic<uint64_t> learnSessionCounter { 0 };
    std::atomic<uint64_t> activeLearnSessionId { 0 };
    std::atomic<bool> learnStartRequested { false };
    std::atomic<bool> learnStopRequested { false };
    std::atomic<bool> learnCancelRequested { false };
    std::atomic<bool> learnAudioCaptureAcknowledged { false };
    std::atomic<bool> shuttingDown { false };
    std::unique_ptr<LearnWorker> learnWorker;
    std::mutex learnWorkerSessionMutex;
    std::shared_ptr<const LearnSessionContext> learnWorkerSession;
    std::atomic<int> learnQueueUsers { 0 };
    std::atomic<bool> learnQueueReconfiguring { false };
    std::atomic<bool> learnQueueReady { false };
    std::atomic<bool> learnQueuePrepareRequested { false };
    std::atomic<bool> learnQueueResetRequested { false };
    std::atomic<double> learnQueueSampleRate { 44100.0 };
    std::atomic<uint64_t> learnQueuePreparedGeneration { 0 };
    std::atomic<uint64_t> learnQueueRequestedGeneration { 0 };
    std::atomic<uint64_t> learnQueueActiveGeneration { 0 };
    std::mutex learnControlMutex;
    std::shared_ptr<LearnWorkerPauseControlForTesting> learnWorkerPauseControlForTesting =
        std::make_shared<LearnWorkerPauseControlForTesting>();
    mutable std::mutex learnMutex;
    mutable std::mutex learnProgressMutex;
    PendingLearnCandidate pendingLearnCandidate;
    // Phase 9: predicted-measurement sidecar for pendingLearnCandidate, guarded
    // by the same learnMutex and kept coherent by sessionId.
    uint64_t pendingDynamicMeasurementSessionId = 0;
    std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> pendingDynamicPredictedMeasurements {};
    LearnProgressSnapshot learnProgress;
    mutable std::mutex mapMutex;
    NotePhaseMapSnapshot messageOwnedNoteMap = NoteMap::makeEmptyNoteMap();
    std::mutex mapTimerCallbackMutex;
    std::mutex mapPublicationMutex;
    NotePhaseMapSnapshot pendingMapPublication = NoteMap::makeEmptyNoteMap();
    bool hasPendingMapPublication = false;
    DynamicStateMap pendingDynamicMapPublication = makeEmptyDynamicStateMap();
    bool hasPendingDynamicMapPublication = false;
    std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates> pendingDynamicPredictedMeasurementPublication {};
    bool hasPendingDynamicPredictedMeasurementPublication = false;
    std::shared_ptr<std::atomic<int>> mapPublicationRetryObserver;
    std::shared_ptr<CallbackPauseControlForTesting> mapTimerCallbackPauseControlForTesting =
        std::make_shared<CallbackPauseControlForTesting>();
    DynamicNoteState dynamicNoteState;
    int dynamicSilenceResetSamples = 12000;

    // Background Analyze. The heavy PhaseFixEngine grid search runs on this
    // single-thread pool so the UI click returns immediately and the audio
    // thread is never touched. resultMutex guards latestFixResult and the
    // analyzed window vectors, which the worker publishes and the message
    // thread reads under lock (never locked on the audio thread).
    juce::ThreadPool analysisThreadPool { 1 };
    std::atomic<AnalyzeState> analyzeState { AnalyzeState::Idle };
    mutable std::mutex resultMutex;

    // Computes a fix from an already-captured bass/kick window. Shared by the
    // synchronous analyzeFix() and the background worker; publishes the result
    // and window under resultMutex.
    PhaseFixResult computeAndPublishFix (const std::vector<float>& bass,
                                          const std::vector<float>& kick,
                                          int numSamples,
                                          const std::function<bool()>& shouldCancel = {});

    // Shared observation path (used by both processBlock() and
    // processBlockBypassed()) so diagnostic metering — Analyze capture, the
    // held-activity trackers, the transient detector, HitCaptureBuffer, the
    // Kick Punch meter, and the scope feed — keeps working whenever a
    // sidechain is routed, even while the corrective DSP itself is bypassed or
    // neutral. Neither allocates, locks, or throws; both are audio-thread-safe.
    //
    // Per-block observation statistics accumulated by processObservationCapture
    // for the activity trackers. Both energy (RMS) and PEAK are tracked: block
    // RMS of a short kick tick dilutes with the host buffer size (~10 dB going
    // 512 -> 4096 samples), so a peak term keeps activity detection
    // buffer-size-independent.
    struct BlockObservationStats
    {
        float bassEnergySum = 0.0f;
        float kickEnergySum = 0.0f;
        float bassPeak = 0.0f;
        float kickPeak = 0.0f;
    };

    // Captures raw (pre-processing) mono bass/kick, low-passed, into rawCapture
    // / the auto-align engine / the dry multi-band meter, and accumulates the
    // block's bass/kick energy and peak for the activity trackers.
    void processObservationCapture (const juce::AudioBuffer<float>& mainBuffer,
                                    const juce::AudioBuffer<float>& sidechainBuffer,
                                    bool hasSidechain,
                                    int numSamples,
                                    BlockObservationStats& statsOut) noexcept;

    // Publishes block-level RMS and the musically-held kick/bass activity and
    // analysis-readiness flags from the stats processObservationCapture()
    // accumulated.
    void updateActivityAndSignalState (bool hasSidechain,
                                       const BlockObservationStats& stats,
                                       int numSamples) noexcept;

    // Per-sample: aligns the sidechain to the current latency, runs the
    // transient detector, feeds HitCaptureBuffer and the Kick Punch meter, the
    // processed multi-band meter, the realtime correlation LPFs, and the
    // (decimated) scope fifo. `mainMono` is whatever the main bus currently
    // sounds like (post-correction in processBlock, post-fixed-delay-only in
    // processBlockBypassed); `sidechainMonoRaw` is the raw, not-yet-latency-
    // aligned sidechain mono sample.
    void pushMetersScopeAndTransientState (float mainMono, float sidechainMonoRaw) noexcept;
    ParameterSnapshot captureCurrentParameterSnapshot() const;
    void restoreParameterSnapshot (const ParameterSnapshot&);
    // Captures the rollback bundle exactly once (no-op if already valid), so the
    // first audible-state change stores the pre-change state and later
    // Analyze/Apply operations leave the rollback point untouched.
    void ensureRevertBundleCaptured();
    void serviceLearnAudioCommands() noexcept;
    void drainPendingMapUpdates() noexcept;
    // Phase 7 New Dynamic runtime helpers (audio-thread, allocation-free).
    void drainDynamicMapUpdates() noexcept;
    // Phase 9 measurement helpers (audio-thread, allocation-free).
    void drainDynamicMeasurementCaptures() noexcept;
    void drainDynamicMeasurementScores() noexcept;
    DynamicInputStatus classifyDynamicInputStatus (bool sidechainPresent) const noexcept;
    // Section 15 (audio-thread, allocation-free): drains
    // DynamicProductionRuntime's same-thread staging ring into
    // recentUnknownQueue for the message thread to later coalesce.
    void drainRecentUnknownEvents() noexcept;
    void publishDynamicRuntimeSnapshot (bool sidechainPresent, bool bypassActive) noexcept;
    bool serviceDynamicMeasurementWorkerStep();
    void classifyDynamicTransportForNewRuntime (int numSamples) noexcept;
    void fillRawDynamicFingerprintInputs (const juce::AudioBuffer<float>& mainBuffer,
                                          const juce::AudioBuffer<float>& sidechainBuffer,
                                          bool hasSidechain, int numSamples) noexcept;
    // Renders the New Dynamic correction into mainBuffer (shadowOnly discards the
    // corrective output but still advances the runtime for bypass continuity).
    void renderNewDynamicRuntime (juce::AudioBuffer<float>& mainBuffer,
                                  const juce::AudioBuffer<float>& sidechainBuffer,
                                  bool hasSidechain, int numSamples, bool shadowOnly) noexcept;
    void runLearnWorker (uint64_t sessionId, LearnSessionContext context);
    bool prepareLearnQueueIfSafe();
    bool resetLearnQueueIfSafe();
    bool enterLearnQueue() noexcept;
    void leaveLearnQueue() noexcept;
    bool beginLearnQueueMutation() noexcept;
    void endLearnQueueMutation() noexcept;
    void requestMapPublication (const NotePhaseMapSnapshot& map);
    bool retryMapPublication();
    void requestDynamicMapPublication (const DynamicStateMap& map);
    bool retryDynamicMapPublication();
    void requestDynamicPredictedMeasurementPublication (
        const std::array<DynamicMeasurementSummary, DynamicMeasurementContract::kMaxRetainedStates>& predicted);
    bool retryDynamicPredictedMeasurementPublication();
    bool pauseLearnWorkerForTesting (LearnState state, uint64_t sessionId);
    void clearPendingLearnCandidate();
    void cancelLearnLocked();
    juce::String getLearnApplyBlockedReason (const PendingLearnCandidate&) const;
    void invalidateLearnSession();
    void resetResolvedLearnStateToIdle();
    bool learnStateIsActivelyMutating() const noexcept;
    float readParameterValue (const char* id, float fallback) const;
    void setParameterValueWithGesture (const char* id, float value);
    void initialiseCompareSlotsIfNeeded();
    void loadCompareSlotsFromState();
    void writeCompareSlotsToState();
    static ParameterSnapshot makeFactoryPresetSnapshot (int index);
    RuntimeBaseSettings readCurrentRuntimeBaseSettings (float delayMs,
                                                        bool polarityInvert,
                                                        bool crossoverEnabled,
                                                        float crossoverHz,
                                                        int allpassStages,
                                                        int delayInterpolationIndex) const noexcept;

    int lastInterpChoice = 0;
    int lastStageChoice = 0;
    float lastRotatorFreq = -1.0f;
    float lastRotatorQ = -1.0f;
    bool lastDelayActive = false;

    // Scope decimation: only push 1 in N samples to the scope fifo so the
    // display shows ~1 second of audio and scrolls slowly enough to read.
    // The correlation meter still receives every sample. Set in prepareToPlay
    // from the sample rate.
    int scopeDecimationFactor = 1;
    int scopeDecimationCounter = 0;
    int rawScopeDecimationCounter = 0;

    std::atomic<bool> spectrumCaptureEnabled { false };

    // Live multi-band meters update every Nth sample (EMA window scaled to match).
    static constexpr int meterDecimationFactor = 2;
    int dryMeterDecimationCounter = 0;
    int processedMeterDecimationCounter = 0;

    // Avoid recomputing Linkwitz-Riley coefficients every block when the
    // crossover frequency hasn't moved.
    float lastPublishedCrossoverHz = -1.0f;

    std::atomic<bool> sidechainReferenceAvailable { false };
    std::atomic<bool> tempoAvailable { false };
    std::atomic<float> latestBpm { 0.0f };
    std::atomic<float> bassSignalRms { 0.0f };
    std::atomic<float> kickSignalRms { 0.0f };

    // Musically-aware activity detection. Instant per-block RMS flickers to
    // "no signal" in every gap between kick transients; these trackers HOLD an
    // active verdict for ~500 ms after the last time the level crossed a small
    // threshold, so a steady loop reads continuously active. Updated once per
    // block; the resulting held-activity flags are published as atomics for the
    // editor's status classifier (kick/bass detected recently + enough material
    // captured), which is the primary status source rather than instant RMS.
    SignalActivityTracker kickActivity;
    SignalActivityTracker bassActivity;

    // Grace window keeping analysisMaterialReady true for a while after the
    // held activity lapses (e.g. transport stopped), so the user can still
    // click Analyze on the audio they just played. Counted down in samples on
    // the audio thread; bounded so hours-old material eventually reads stale.
    int materialReadyHoldSamples = 0;

    std::atomic<bool> kickActiveHeld { false };
    std::atomic<bool> bassActiveHeld { false };
    std::atomic<bool> analysisSignalUsable { false };
    std::atomic<bool> analysisMaterialReady { false };
    int currentProgramIndex = 3;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KickLockAudioProcessor)
};
