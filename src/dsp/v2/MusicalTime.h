#pragma once

#include <cmath>

namespace kicklock::v2
{
struct MusicalTime
{
    enum class Unit { Ms, ThirtySecond, Sixteenth, DottedSixteenth, TripletSixteenth,
                      Eighth, DottedEighth, TripletEighth, Quarter, Half };
    static double milliseconds(Unit unit, double ms, double bpm) noexcept
    {
        if (!(bpm > 0) || !std::isfinite(bpm))
            bpm = 120;
        double beats = 0;
        switch (unit)
        {
            case Unit::Ms: return ms;
            case Unit::ThirtySecond: beats = 0.125; break;
            case Unit::Sixteenth: beats = 0.25; break;
            case Unit::DottedSixteenth: beats = 0.375; break;
            case Unit::TripletSixteenth: beats = 1.0 / 6; break;
            case Unit::Eighth: beats = 0.5; break;
            case Unit::DottedEighth: beats = 0.75; break;
            case Unit::TripletEighth: beats = 1.0 / 3; break;
            case Unit::Quarter: beats = 1; break;
            case Unit::Half: beats = 2; break;
        }
        return 60000 * beats / bpm;
    }
};
}
