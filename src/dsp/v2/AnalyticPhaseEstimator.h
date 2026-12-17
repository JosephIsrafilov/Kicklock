#pragma once

#include <array>
#include <complex>
#include <span>
#include <vector>

namespace kicklock::v2
{
class AnalyticPhaseEstimator
{
public:
    static constexpr int kFftSize = 512;

    struct LowPass
    {
        void prepare(double rate, double cutoffHz = 200.0) noexcept;
        double process(double input) noexcept;
    private:
        struct Biquad
        {
            double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        };
        std::array<Biquad, 2> sections {};
    };
    struct Accumulator
    {
        double c = 0, s = 0, kickEnergy = 0, bassEnergy = 0, weight = 0;
        void add(double kick, double i, double q, double w = 1) noexcept;
        void follow(double kick, double i, double q, double alpha) noexcept;
    };
    struct Result
    {
        double radians = 0, coherence = 0, dominantHz = 60;
        bool valid = false;
        bool inverted = false;
        bool protectAttack = false;
    };

    void prepare(double rate, int envelopeDelaySamples = 0);
    // Full-rate history window size (kFftSize * decimFactor).
    int getTransformSize() const noexcept { return historySize; }
    // Chronological, already low-passed (at most 200 Hz) full-rate samples.
    Result lookahead(std::span<const double> kick, std::span<const double> bass,
                     int first, int count, int hannOffset, int hannWidth,
                     bool wasInverted, Accumulator& sums, int attackStart = -1, int attackCount = 0) noexcept;
    static Result evaluate(const Accumulator& sums, bool wasInverted) noexcept;

private:
    using Complex = std::complex<double>;
    void transform(bool inverse) noexcept;
    std::array<Complex, kFftSize> work {};
    std::array<Complex, kFftSize / 2> roots {};
    std::array<int, kFftSize> reversed {};
    double rate = 48000;
    double effectiveRate = 6000;
    int envelopeDelay = 0;
    int decimFactor = 8;
    int historySize = 4096;
};
}
