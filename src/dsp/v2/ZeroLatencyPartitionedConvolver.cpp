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
        channel.write = partitionSize - 1;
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
    for (int index = 0; index < basisSize; ++index)
    {
        const float weight = weights[index];
        for (int tap = 0; tap < partitionSize; ++tap)
            taps[tap] += weight * basis.taps[index][tap];
        for (std::size_t partition = 0; partition < spectra.size(); ++partition)
            for (int bin = 0; bin <= partitionSize; ++bin)
                spectra[partition][bin] += weight * basis.partitions[index][partition][bin];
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
                const float wi = inverse ? -root.imag() : root.imag();
                const auto even = data[start + i];
                const auto odd = data[start + i + width / 2];
                const float re = odd.real() * root.real() - odd.imag() * wi;
                const float im = odd.real() * wi + odd.imag() * root.real();
                data[start + i] = {even.real() + re, even.imag() + im};
                data[start + i + width / 2] = {even.real() - re, even.imag() - im};
            }
    if (inverse)
        for (auto& value : data)
            value *= 1.0f / fftSize;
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
        int k = 0;
#if JUCE_INTEL && JUCE_USE_SIMD && defined(__SSE2__)
        // std::complex array storage is interleaved real/imaginary pairs.
        const auto* x = reinterpret_cast<const float*>(input.data());
        const auto* h = reinterpret_cast<const float*>(kernel.data());
        auto* sum = reinterpret_cast<float*>(scratch.data());
        const auto sign = _mm_setr_ps(-0.0f, 0.0f, -0.0f, 0.0f);
        for (; k < partitionSize; k += 2)
        {
            const auto xv = _mm_loadu_ps(x + 2 * k);
            const auto hv = _mm_loadu_ps(h + 2 * k);
            const auto re = _mm_shuffle_ps(xv, xv, _MM_SHUFFLE(2, 2, 0, 0));
            const auto im = _mm_shuffle_ps(xv, xv, _MM_SHUFFLE(3, 3, 1, 1));
            const auto swapped = _mm_shuffle_ps(hv, hv, _MM_SHUFFLE(2, 3, 0, 1));
            const auto product = _mm_add_ps(_mm_mul_ps(re, hv), _mm_xor_ps(_mm_mul_ps(im, swapped), sign));
            _mm_storeu_ps(sum + 2 * k, _mm_add_ps(_mm_loadu_ps(sum + 2 * k), product));
        }
#endif
        for (; k <= partitionSize; ++k)
        {
            const auto x = input[k], h = kernel[k], sum = scratch[k];
            scratch[k] = {sum.real() + (x.real() * h.real() - x.imag() * h.imag()),
                          sum.imag() + (x.real() * h.imag() + x.imag() * h.real())};
        }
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
    channel.dirty.fill(true);
}

void ZeroLatencyPartitionedConvolver::pushSample(Channel& channel, float input) noexcept
{
    channel.current[partitionSize - 1 - channel.write] = input;
    channel.direct[channel.write] = channel.direct[channel.write + partitionSize] = input;
}

void ZeroLatencyPartitionedConvolver::advanceSample(Channel& channel) noexcept
{
    channel.write = (channel.write - 1) & (partitionSize - 1);
    if (channel.write == partitionSize - 1)
        finishBlock(channel);
}

float ZeroLatencyPartitionedConvolver::directSample(const Channel& channel, int slot) const noexcept
{
    // Mirrored ring gives the dot product a contiguous, newest-first window.
    const auto* signal = channel.direct.data() + channel.write;
    const auto& taps = directTaps[slot];
#if JUCE_INTEL && JUCE_USE_SIMD && defined(__SSE2__)
    auto a = _mm_setzero_ps(), b = a;
    for (int tap = 0; tap < partitionSize; tap += 8)
    {
        a = _mm_add_ps(a, _mm_mul_ps(_mm_loadu_ps(signal + tap), _mm_loadu_ps(taps.data() + tap)));
        b = _mm_add_ps(b, _mm_mul_ps(_mm_loadu_ps(signal + tap + 4), _mm_loadu_ps(taps.data() + tap + 4)));
    }
    float lanes[4];
    _mm_storeu_ps(lanes, _mm_add_ps(a, b));
    const float direct = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
#else
    float a = 0, b = 0, c = 0, d = 0;
    for (int tap = 0; tap < partitionSize; tap += 4)
    {
        a += signal[tap] * taps[tap];
        b += signal[tap + 1] * taps[tap + 1];
        c += signal[tap + 2] * taps[tap + 2];
        d += signal[tap + 3] * taps[tap + 3];
    }
    const float direct = (a + b) + (c + d);
#endif
    return direct + channel.tail[slot][partitionSize - 1 - channel.write];
}

void ZeroLatencyPartitionedConvolver::feedSampleOnly(int index, float input) noexcept
{
    auto& channel = channels[index];
    pushSample(channel, input);
    advanceSample(channel);
}

float ZeroLatencyPartitionedConvolver::processSample(int index, float input, float* second, int activeSlot) noexcept
{
    auto& channel = channels[index];
    pushSample(channel, input);
    if (channel.dirty[activeSlot])
        renderTail(channel, activeSlot);
    const float first = directSample(channel, activeSlot);
    if (second != nullptr)
    {
        const int slot = 1 - activeSlot;
        if (channel.dirty[slot])
            renderTail(channel, slot);
        *second = directSample(channel, slot);
    }
    advanceSample(channel);
    return first;
}

void ZeroLatencyPartitionedConvolver::process(const float* const* input, float* const* output, int frames) noexcept
{
    for (int channel = 0; channel < channelCount; ++channel)
        for (int i = 0; i < frames; ++i)
            output[channel][i] = processSample(channel, input[channel][i]);
}
}
