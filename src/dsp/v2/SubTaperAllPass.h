#pragma once

#include "ZeroLatencyPartitionedConvolver.h"
#include <memory>

namespace kicklock::v2
{
class SubTaperAllPassFIR
{
public:
    void prepare(double sampleRate, int channels, double radians = 0, double f1 = 120, double f2 = 300);
    void reset() noexcept;
    // Synchronous kernel synthesis. Serialize with process(); intended for
    // control-rate use and requires a caller-managed processing budget.
    void setPhase(double radians, double f1 = 120, double f2 = 300) noexcept;
    void process(const float* const* input, float* const* output, int frames) noexcept;
    int getLatencySamples() const noexcept { return latency; }

private:
    using Complex = std::complex<float>;
    void synthesize(std::vector<float>& output, double radians, double f1, double f2) noexcept;

    ZeroLatencyPartitionedConvolver convolution;
    std::unique_ptr<juce::dsp::FFT> synthesisFft;
    std::vector<Complex> frequency;
    std::vector<Complex> time;
    std::array<std::vector<float>, 2> kernels;
    std::vector<float> window;
    double rate = 48000;
    int channels = 0;
    int latency = 0;
    int active = 0;
    int position = 0;
    int length = 1;
};

class LiveSubTaperAllPass
{
public:
    void prepare(double sampleRate, int channels, double radians = 0, double referenceHz = 60) noexcept;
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
