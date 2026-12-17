#include "dsp/v2/HitReadout.h"
#include "dsp/v2/ScopeTriggerQueue.h"
#include "dsp/v2/TripleBuffer.h"
#include "dsp/v2/AnalyticPhaseEstimator.h"
#include "dsp/v2/KickOnsetDetector.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
using namespace kicklock::v2;

int main()
{
    for (int delay : {0, 1536, 4608})
    {
        ScopeTriggerQueue triggers;
        for (int i = 0; i < 100000; ++i)
        {
            const bool due = i >= delay && (i-delay) % 960 == 0;
            assert(triggers.tick(i % 960 == 0, delay) == due);
        }
    }
    KickOnsetDetector changedRate;
    changedRate.prepare(44100);
    changedRate.prepare(96000);
    int detected = 0;
    for (int i = 0; i < 15000; ++i)
    {
        const double pulse = i % 7000 < 100 ? 0.8 : 0;
        if (changedRate.processSample(pulse, pulse)) ++detected;
    }
    assert(detected == 2);
    // Eight quarter-note kicks at 100 BPM with one missing bass note.
    for (int rate : {44100, 48000, 96000})
    {
        KickOnsetDetector detector;
        detector.prepare(rate);
        // A decaying sine represents one long kick, not one hit per cycle.
        for (double hz : {40., 45., 50., 55., 60.})
        {
            detector.reset();
            detector.setParameters(-24, 120);
            int triggers = 0;
            for (int n = 0; n < rate * 3 / 5; ++n)
            {
                const double t = double(n) / rate;
                const double k = 0.6 * std::exp(-3.2*t) * std::sin(6.283185307179586*hz*t);
                triggers += detector.processSample(k, k);
            }
            assert(triggers == 1);
        }
        for (int spacing : {40, 80, 150})
        {
            detector.reset();
            detector.setParameters(-24, 0.75 * spacing);
            int triggers = 0;
            for (int n = 0; n < 6 * (rate * spacing / 1000); ++n)
            {
                const double t = double(n % (rate * spacing / 1000)) / rate;
                const double k = 0.75 * std::exp(-t / 0.09)
                    * std::sin(6.283185307179586 * (50*t + 0.65*(1-std::exp(-t/0.004))));
                triggers += detector.processSample(k, k);
            }
            assert(triggers == 6);
        }
        detector.reset();
        detector.setParameters(-24, 120);
        int count = 0;
        for (int beat = 0; beat < 8; ++beat)
        {
            AnalyticPhaseEstimator::Accumulator sums;
            for (int n = 0; n < rate * 3 / 5; ++n)
            {
                const double t = double(n) / rate;
                const double phase = 6.283185307179586 * 60 * t;
                const double kick = std::exp(-25*t) * std::sin(phase);
                if (detector.processSample(kick, kick)) ++count;
                const double bass = beat == 4 ? 0 : 0.45;
                if (t >= .004 && t < .068)
                    sums.add(kick, bass * std::sin(phase), bass * std::cos(phase));
            }
            assert(AnalyticPhaseEstimator::evaluate(sums, false).valid == (beat != 4));
        }
        assert(count == 8);
    }
    for (double bpm : {60., 100., 128., 180.})
    {
        HitReadout history;
        ScopeFrame f {};
        for (unsigned hit = 1; hit <= 12; ++hit)
        {
            f.triggerSeq = hit;
            const bool accepted = hit != 5;
            f.clashMap[(hit-1)%8] = {0.82f, 91, -4, accepted, hit};
            for (int i = 0; i < std::lround(60 * 60 / bpm); ++i)
            {
                f.sidechainPresent = f.sidechainDetected = i < 15;
                f.alignmentValid = accepted && i >= 4 && i < 14;
                f.alignmentRejected = !accepted && i >= 4 && i < 15;
                f.coherence = f.alignmentValid ? 0.82f : 0;
                history.update(f, 1./60, bpm, true);
                assert(f.hasLastHit == (hit > 1 || i >= 4));
                if (i >= 4) assert(f.lastHitValid == accepted);
                if (f.hasLastHit && f.lastHitValid)
                    assert(f.lastHitAngle == 91 && f.lastHitCoherence == 0.82f);
                if (i >= 15) assert(!f.alignmentValid && !f.sidechainPresent);
            }
        }
        history.update(f, 2, bpm, true);
        assert(!f.hasLastHit);
        for (int reset = 0; reset < 5; ++reset)
        {
            f = {};
            f.sidechainDetected = f.sidechainPresent = f.alignmentValid = true;
            history.update(f, .01, bpm, true);
            assert(f.hasLastHit);
            f.sidechainDetected = f.alignmentValid = false;
            f.bypassed = reset == 0;
            f.alignMode = reset == 1 ? 2 : reset == 2 ? 1 : 0;
            f.latencyMode = reset == 3 ? 1 : 0;
            history.update(f, .01, bpm, reset != 4);
            assert(!f.hasLastHit);
        }
    }
    TripleBuffer<ScopeFrame> completed, rolling;
    ScopeFrame f {};
    f.triggerLocked = true;
    completed.publish(f);
    rolling.publish(f);
    f.triggerLocked = false;
    rolling.publish(f);
    assert(completed.read(f) && f.triggerLocked);
    assert(rolling.read(f) && !f.triggerLocked);
}
