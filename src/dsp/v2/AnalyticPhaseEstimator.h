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
    struct LowPass
    {
        void prepare(double rate) noexcept;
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
    };

    struct Energy16
    {
        void add(double kick, double i, double q, double weight) noexcept;
        static Result best(const std::array<Energy16, 2>& sums, int channels) noexcept;
        Accumulator terms;
        double qq = 0, iq = 0;
    };

    void prepare(double rate);
    int getTransformSize() const noexcept { return static_cast<int>(work.size()); }
    // Chronological, already filtered samples. The Hann window selects
    // [first, first + count) within these samples.
    Result lookahead(std::span<const double> kick, std::span<const double> bass,
                     int first, int count, int hannOffset, int hannWidth,
                     bool wasInverted, Accumulator& sums, int bodySamples = 0) noexcept;
    static Result evaluate(const Accumulator& sums, bool wasInverted) noexcept;

private:
    using Complex = std::complex<double>;
    void transform(bool inverse) noexcept;
    std::vector<Complex> work, roots;
    std::vector<int> reversed;
    double rate = 48000;
};
}
