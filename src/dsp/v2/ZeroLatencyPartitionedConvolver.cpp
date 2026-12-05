#include "ZeroLatencyPartitionedConvolver.h"
#include <algorithm>
#include <cassert>
#include <numbers>

namespace kicklock::v2
{
void ZeroLatencyPartitionedConvolver::prepare(int count, std::span<const float> impulse, bool reserveSecondKernel)
{
    channelCount = std::clamp(count, 1, 2);
    partitionCount = std::max(1, static_cast<int>((impulse.size() + partitionSize - 1) / partitionSize));
    slotCount = reserveSecondKernel ? 2 : 1;
    for (int slot = 0; slot < slotCount; ++slot)
        partitions[slot].resize(static_cast<std::size_t>(partitionCount - 1));
    for (int channel = 0; channel < channelCount; ++channel)
        channels[channel].history.resize(static_cast<std::size_t>(partitionCount - 1));

    for (int i = 0; i < fftSize; ++i)
        bitReverse[i] = (i == 0 ? 0 : (bitReverse[i / 2] >> 1) | ((i & 1) * (fftSize / 2)));
    for (int i = 0; i < fftSize / 2; ++i)
        roots[i] = static_cast<Complex>(std::polar(1.0, -2.0 * std::numbers::pi * i / fftSize));

    reset();
    for (int slot = 0; slot < slotCount; ++slot)
        loadKernel(slot, impulse, true);
}

void ZeroLatencyPartitionedConvolver::reset() noexcept
{
    for (auto& channel : channels)
    {
        std::fill(channel.history.begin(), channel.history.end(), Spectrum {});
        channel.tail = {};
        channel.dirty = {};
        channel.previous = {};
        channel.current = {};
        channel.direct = {};
        channel.write = 0;
        channel.head = 0;
    }
}

void ZeroLatencyPartitionedConvolver::replaceKernel(int slot, std::span<const float> impulse) noexcept
{
    assert(slot >= 0 && slot < slotCount && impulse.size() <= static_cast<std::size_t>(partitionCount * partitionSize));
    loadKernel(slot, impulse, false);
    for (int channel = 0; channel < channelCount; ++channel)
        renderTail(channels[channel], slot);
}

void ZeroLatencyPartitionedConvolver::swapBasis(Basis& replacement) noexcept
{
    basis.taps.swap(replacement.taps);
    basis.partitions.swap(replacement.partitions);
}

void ZeroLatencyPartitionedConvolver::blendKernels(int destination, int source, float amount) noexcept
{
    for (int i = 0; i < partitionSize; ++i)
        directTaps[destination][i] = std::lerp(directTaps[destination][i], directTaps[source][i], amount);
    for (std::size_t p = 0; p < partitions[destination].size(); ++p)
        for (int bin = 0; bin <= partitionSize; ++bin)
        {
            auto& value = partitions[destination][p][bin];
            value += amount * (partitions[source][p][bin] - value);
        }
    for (int channel = 0; channel < channelCount; ++channel)
        channels[channel].dirty[destination] = true;
}

void ZeroLatencyPartitionedConvolver::prepareBasis(int index, std::span<const float> impulse)
{
    // Slot zero is temporary storage during non-RT basis preparation.
    loadKernel(0, impulse, true);
    this->basis.taps[index] = directTaps[0];
    this->basis.partitions[index] = partitions[0];
}

void ZeroLatencyPartitionedConvolver::setBasisWeights(int slot, const BasisWeights& weights) noexcept
{
    auto& taps = directTaps[slot];
    auto& spectra = partitions[slot];
    taps.fill(0);
    std::fill(spectra.begin(), spectra.end(), Spectrum {});
    for (int basis = 0; basis < basisSize; ++basis)
    {
        const float weight = weights[basis];
        for (int tap = 0; tap < partitionSize; ++tap)
            taps[tap] += weight * this->basis.taps[basis][tap];
        for (std::size_t partition = 0; partition < spectra.size(); ++partition)
            for (int bin = 0; bin <= partitionSize; ++bin)
                spectra[partition][bin] += weight * this->basis.partitions[basis][partition][bin];
    }
    // Recompute the already buffered overlap on the next process call.
    for (int channel = 0; channel < channelCount; ++channel)
        channels[channel].dirty[slot] = true;
}

void ZeroLatencyPartitionedConvolver::loadKernel(int slot, std::span<const float> impulse, bool preparing) noexcept
{
    directTaps[slot].fill(0);
    std::copy_n(impulse.begin(), std::min(impulse.size(), directTaps[slot].size()), directTaps[slot].begin());
    for (int partition = 1; partition < partitionCount; ++partition)
    {
        kernelInput.fill({});
        for (int i = 0; i < partitionSize; ++i)
        {
            const auto index = static_cast<std::size_t>(partition * partitionSize + i);
            if (index < impulse.size())
                kernelInput[i] = impulse[index];
        }
        auto& spectrum = partitions[slot][partition - 1];
        if (preparing)
            kernelFft.perform(kernelInput.data(), spectrum.data(), false);
        else
        {
            transform(kernelInput, false);
            spectrum = kernelInput;
        }
    }
}

void ZeroLatencyPartitionedConvolver::transform(Spectrum& data, bool inverse) const noexcept
{
    // JUCE's generic FFT takes a SpinLock even for a private FFT instance.
    // Use the precomputed radix-2 plan on the audio path.
    for (int i = 0; i < fftSize; ++i)
        if (bitReverse[i] > i)
            std::swap(data[i], data[bitReverse[i]]);

    for (int width = 2; width <= fftSize; width *= 2)
        for (int start = 0; start < fftSize; start += width)
            for (int i = 0; i < width / 2; ++i)
            {
                const auto root = roots[i * (fftSize / width)];
                const auto even = data[start + i];
                const auto odd = data[start + i + width / 2] * (inverse ? std::conj(root) : root);
                data[start + i] = even + odd;
                data[start + i + width / 2] = even - odd;
            }
    if (inverse)
        for (auto& value : data)
            value /= static_cast<float>(fftSize);
}

void ZeroLatencyPartitionedConvolver::renderTail(Channel& channel, int slot) noexcept
{
    channel.dirty[slot] = false;
    const int tails = partitionCount - 1;
    if (tails == 0)
        return;

    scratch.fill({});
    int historyIndex = channel.head;
    for (const auto& kernel : partitions[slot])
    {
        const auto& input = channel.history[historyIndex];
        for (int k = 0; k <= partitionSize; ++k)
            scratch[k] += input[k] * kernel[k];
        historyIndex = historyIndex == 0 ? tails - 1 : historyIndex - 1;
    }
    for (int k = 1; k < partitionSize; ++k)
        scratch[fftSize - k] = std::conj(scratch[k]);
    transform(scratch, true);
    for (int i = 0; i < partitionSize; ++i)
        channel.tail[slot][i] = scratch[partitionSize + i].real();
}

void ZeroLatencyPartitionedConvolver::finishBlock(Channel& channel) noexcept
{
    if (partitionCount < 2)
        return;
    channel.head = (channel.head + 1) % (partitionCount - 1);
    for (int i = 0; i < partitionSize; ++i)
    {
        scratch[i] = channel.previous[i];
        scratch[i + partitionSize] = channel.current[i];
    }
    transform(scratch, false);
    channel.history[channel.head] = scratch;
    channel.previous = channel.current;
    for (int slot = 0; slot < slotCount; ++slot)
        renderTail(channel, slot);
}

float ZeroLatencyPartitionedConvolver::processSample(int index, float input, float* second) noexcept
{
    auto& channel = channels[index];
    for (int slot = 0; slot < slotCount; ++slot)
        if (channel.dirty[slot])
            renderTail(channel, slot);
    const int write = channel.write;
    channel.current[write] = input;
    channel.direct[write] = input;
    float first = channel.tail[0][write];
    float reserve = channel.tail[1][write];
    for (int tap = 0; tap < partitionSize; ++tap)
    {
        const float sample = channel.direct[(write - tap) & (partitionSize - 1)];
        first += sample * directTaps[0][tap];
        if (second != nullptr)
            reserve += sample * directTaps[1][tap];
    }
    if (second != nullptr)
        *second = reserve;
    channel.write = (write + 1) & (partitionSize - 1);
    if (channel.write == 0)
        finishBlock(channel);
    return first;
}

void ZeroLatencyPartitionedConvolver::process(const float* const* input, float* const* output, int frames) noexcept
{
    for (int channel = 0; channel < channelCount; ++channel)
        for (int i = 0; i < frames; ++i)
            output[channel][i] = processSample(channel, input[channel][i]);
}
}
