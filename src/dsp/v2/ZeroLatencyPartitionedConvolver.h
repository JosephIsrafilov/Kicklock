#pragma once

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <span>
#include <vector>

namespace kicklock::v2
{
class ZeroLatencyPartitionedConvolver
{
public:
    static constexpr int partitionSize = 128;
    void prepare(int channels, std::span<const float> impulse, bool reserveSecondKernel = false);
    void reset() noexcept;
    // Call on the processing thread or when it is stopped. Capacity is fixed by prepare().
    void replaceKernel(int slot, std::span<const float> impulse) noexcept;
    static constexpr int basisSize = 11;
    static constexpr int fftSize = 2 * partitionSize;
    using Complex = std::complex<float>;
    using Spectrum = std::array<Complex, fftSize>;
    using Block = std::array<float, partitionSize>;
    struct Basis
    {
        std::array<Block, basisSize> taps {};
        std::array<std::vector<Spectrum>, basisSize> partitions;
    };
    void swapBasis(Basis& replacement) noexcept;
    void blendKernels(int destination, int source, float amount) noexcept;
    void prepareBasis(int index, std::span<const float> impulse);
    using BasisWeights = std::array<float, basisSize>;
    void setBasisWeights(int slot, const BasisWeights& weights) noexcept;
    void process(const float* const* input, float* const* output, int frames) noexcept;
    float processSample(int channel, float input, float* secondOutput = nullptr, int activeSlot = 0) noexcept;
    void feedSampleOnly(int channel, float input) noexcept;
    int getLatencySamples() const noexcept { return 0; }

private:
    struct Channel
    {
        std::vector<Spectrum> history;
        std::array<Block, 2> tail {};
        std::array<float, 2 * partitionSize> direct {};
        Block previous {};
        Block current {};
        std::array<bool, 2> dirty {};
        int write = 0;
        int head = 0;
    };

    void loadKernel(int slot, std::span<const float> impulse, bool preparing) noexcept;
    void transform(Spectrum& data, bool inverse) const noexcept;
    void renderTail(Channel& channel, int slot) noexcept;
    void finishBlock(Channel& channel) noexcept;
    void pushSample(Channel& channel, float input) noexcept;
    void advanceSample(Channel& channel) noexcept;
    float directSample(const Channel& channel, int slot) const noexcept;

    std::array<Channel, 2> channels;
    std::array<Block, 2> directTaps {};
    std::array<std::vector<Spectrum>, 2> partitions;
    Basis basis;
    Spectrum scratch {};
    Spectrum kernelInput {};
    std::array<Complex, fftSize / 2> roots {};
    std::array<int, fftSize> bitReverse {};
    juce::dsp::FFT kernelFft { 8 };
    int channelCount = 0;
    int partitionCount = 0;
    int slotCount = 1;
};
}
