#pragma once

#include "ZeroLatencyPartitionedConvolver.h"

namespace kicklock::v2
{
class SubTaperAllPassFIR
{
public:
    void prepare(double sampleRate, int channels, double radians = 0, double f1 = 120, double f2 = 300,
                 int maximumLatency = 0);
    void reset() noexcept;
    // Non-RT configuration. Rebuilds the basis and clears convolution history.
    void setTaperRange(double f1, double f2);
    using Basis = ZeroLatencyPartitionedConvolver::Basis;
    static Basis buildBasis(double rate, double f1, double f2, int maximumLatency);
    void transitionToBasis(Basis& basis) noexcept;
    // RT-safe, serialized with process().
    void setPhase(double radians) noexcept;
    void process(const float* const* input, float* const* output, int frames) noexcept;
    void feedSampleOnly(const float* const* input) noexcept;
    int getLatencySamples() const noexcept { return latency; }

private:
    using Weights = ZeroLatencyPartitionedConvolver::BasisWeights;
    static Weights weightsFor(double radians) noexcept;
    void commitPhase(double radians) noexcept;
    void maybeApplyPendingPhase() noexcept;
    ZeroLatencyPartitionedConvolver convolution;
    double target = 0;
    double desiredTarget = 0;
    double rate = 48000;
    int channels = 0;
    int latency = 0;
    int active = 0;
    int position = 0;
    int length = 1;
    int framesSinceUpdate = 0;
    int minUpdateSamples = 1;
};

class LiveSubTaperAllPass
{
public:
    void prepare(double sampleRate, int channels, double radians = 0, double referenceHz = 60,
                 double fadeMs = 12) noexcept;
    void reset() noexcept;
    void setPhase(double radians, double referenceHz = 60) noexcept;
    void process(const double* const* input, double* const* output, int frames) noexcept;
    int getLatencySamples() const noexcept { return 0; }

private:
    struct Coefficients
    {
        double a = 0;
        double sign = 1;
        bool passthrough = true;
        bool operator==(const Coefficients&) const = default;
    };
    struct Branch
    {
        Coefficients coefficients;
        std::array<double, 2> previousOutput {};
        double process(int channel, double input, double previousInput) noexcept;
    };
    Coefficients design(double radians, double referenceHz) const noexcept;
    void startFade(Coefficients next) noexcept;

    double rate = 48000;
    int channels = 0;
    int length = 1;
    int position = 0;
    int active = 0;
    std::array<double, 2> previousInput {};
    std::array<Branch, 2> branch {};
    Coefficients target;
};
}
