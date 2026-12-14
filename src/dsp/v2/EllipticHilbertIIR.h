#pragma once

#include <array>

namespace kicklock::v2
{
class EllipticHilbertIIR
{
public:
    void prepare(double sampleRate, int channels, bool highOrder = false) noexcept;
    void reset() noexcept;
    void process(const double* const* input, double* const* inPhase,
                 double* const* quadrature, int frames) noexcept;
    int getLatencySamples() const noexcept { return 0; }

private:
    struct Section
    {
        double x[2] {};
        double y[2] {};
        double process(double input, double coefficient, int parity) noexcept;
    };
    struct Channel
    {
        std::array<Section, 8> delayed {};
        std::array<Section, 8> direct {};
        double previous = 0;
        int parity = 0;
    };
    std::array<Channel, 2> state {};
    std::array<double, 8> delayed {};
    std::array<double, 8> direct {};
    int sections = 0;
    int channels = 0;
};
}
