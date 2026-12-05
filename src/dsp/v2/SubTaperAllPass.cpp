#include "SubTaperAllPass.h"
#include "DspMath.h"

namespace kicklock::v2
{
void SubTaperAllPassFIR::prepare(double sampleRate, int count, double radians, double f1, double f2)
{
    rate = sampleRate;
    channels = std::clamp(count, 1, 2);
    // The DC transition needs twice the Hilbert kernel length to meet the
    // 180-degree magnitude tolerance at 20 Hz.
    latency = 2 * detail::hilbertLatency(rate);
    length = detail::fadeLength(rate, 12);
    int order = 0;
    while ((1 << order) < 16 * latency)
        ++order;
    synthesisFft = std::make_unique<juce::dsp::FFT>(order);
    frequency.resize(static_cast<std::size_t>(synthesisFft->getSize()));
    time.resize(frequency.size());
    window.resize(static_cast<std::size_t>(2 * latency + 1));
    for (int k = -latency; k <= latency; ++k)
        window[k + latency] = static_cast<float>(detail::kaiser(k, latency));
    for (auto& kernel : kernels)
        kernel.resize(window.size());
    synthesize(kernels[0], radians, f1, f2);
    kernels[1] = kernels[0];
    convolution.prepare(channels, kernels[0], true);
    active = 0;
    position = length;
}

void SubTaperAllPassFIR::synthesize(std::vector<float>& output, double radians, double f1, double f2) noexcept
{
    radians = std::isfinite(radians) ? std::remainder(radians, 2 * detail::pi) : 0;
    const double nyquist = rate / 2;
    f1 = std::clamp(std::isfinite(f1) ? f1 : 120.0, 0.0, nyquist);
    f2 = std::clamp(std::isfinite(f2) ? f2 : 300.0, f1, nyquist);
    const int size = synthesisFft->getSize();
    frequency[0] = frequency[size / 2] = 1;
    for (int bin = 1; bin < size / 2; ++bin)
    {
        const double hz = bin * rate / size;
        double weight = hz <= f1 ? 1.0 : 0.0;
        if (hz > f1 && hz < f2)
            weight = 1 - detail::raisedCosine((hz - f1) / (f2 - f1));
        if (hz < 15)
            weight *= detail::raisedCosine(hz / 15);
        frequency[bin] = std::polar(1.0f, static_cast<float>(radians * weight));
        frequency[size - bin] = std::conj(frequency[bin]);
    }
    synthesisFft->perform(frequency.data(), time.data(), true);
    for (int k = -latency; k <= latency; ++k)
        output[k + latency] = window[k + latency] * time[(k + size) % size].real();
}

void SubTaperAllPassFIR::reset() noexcept
{
    if (position < length)
        active = 1 - active;
    position = length;
    convolution.reset();
}

void SubTaperAllPassFIR::setPhase(double radians, double f1, double f2) noexcept
{
    const int reserve = 1 - active;
    if (position < length)
    {
        const float alpha = static_cast<float>(detail::raisedCosine(static_cast<double>(position) / length));
        for (std::size_t tap = 0; tap < kernels[active].size(); ++tap)
            kernels[active][tap] = std::lerp(kernels[active][tap], kernels[reserve][tap], alpha);
        convolution.replaceKernel(active, kernels[active]);
    }
    synthesize(kernels[reserve], radians, f1, f2);
    convolution.replaceKernel(reserve, kernels[reserve]);
    position = 0;
}

void SubTaperAllPassFIR::process(const float* const* input, float* const* output, int frames) noexcept
{
    for (int i = 0; i < frames; ++i)
    {
        const float alpha = position == length ? 0.0f
            : static_cast<float>(detail::raisedCosine(static_cast<double>(position) / length));
        for (int ch = 0; ch < channels; ++ch)
        {
            float second = 0;
            const float first = convolution.processSample(ch, input[ch][i], &second);
            output[ch][i] = active == 0 ? std::lerp(first, second, alpha) : std::lerp(second, first, alpha);
        }
        if (position < length && ++position == length)
            active = 1 - active;
    }
}

void LiveSubTaperAllPass::prepare(double sampleRate, int count, double radians, double referenceHz) noexcept
{
    rate = sampleRate;
    channels = std::clamp(count, 1, 2);
    length = detail::fadeLength(rate, 12);
    target = design(radians, referenceHz);
    reset();
}

void LiveSubTaperAllPass::reset() noexcept
{
    previousInput = {};
    branch = {};
    branch[0].coefficients = target;
    active = 0;
    position = length;
}

LiveSubTaperAllPass::Coefficients LiveSubTaperAllPass::design(double radians, double referenceHz) const noexcept
{
    const double angle = std::isfinite(radians) ? std::remainder(radians, 2 * detail::pi) : 0;
    if (std::abs(angle) < 1e-12)
        return {};
    if (std::abs(std::abs(angle) - detail::pi) < 1e-12)
        return { 0, -1, true };

    // A real first-order all-pass has a phase lag between 0 and pi.
    // Choose its polarity to cover the other half of the phase circle.
    const double sign = angle > 0 ? -1 : 1;
    const double lag = angle > 0 ? detail::pi - angle : -angle;
    const double hz = std::clamp(std::isfinite(referenceHz) ? referenceHz : 60.0,
                                 rate * 1e-9, rate * 0.499999);
    const double t = std::tan(detail::pi * hz / rate);
    const double u = std::tan(lag / 2);
    const double pole = std::nextafter(1.0, 0.0);
    return { std::clamp((t - u) / (t + u), -pole, pole), sign, false };
}

void LiveSubTaperAllPass::startFade(Coefficients next) noexcept
{
    auto& destination = branch[1 - active];
    destination.coefficients = next;
    destination.previousOutput = previousInput;
    position = 0;
}

void LiveSubTaperAllPass::setPhase(double radians, double referenceHz) noexcept
{
    target = design(radians, referenceHz);
    if (position == length && !(branch[active].coefficients == target))
        startFade(target);
}

double LiveSubTaperAllPass::Branch::process(int channel, double input, double previousInput) noexcept
{
    const auto a = coefficients.a;
    previousOutput[channel] = coefficients.passthrough ? input
        : a * (input - previousOutput[channel]) + previousInput;
    return coefficients.sign * previousOutput[channel];
}

void LiveSubTaperAllPass::process(const double* const* input, double* const* output, int frames) noexcept
{
    for (int i = 0; i < frames; ++i)
    {
        const double alpha = position == length ? 0 : detail::raisedCosine(static_cast<double>(position) / length);
        for (int ch = 0; ch < channels; ++ch)
        {
            const double x = input[ch][i];
            const double old = branch[active].process(ch, x, previousInput[ch]);
            output[ch][i] = position == length ? old
                : std::lerp(old, branch[1 - active].process(ch, x, previousInput[ch]), alpha);
            previousInput[ch] = x;
        }
        if (position < length && ++position == length)
        {
            active = 1 - active;
            if (!(branch[active].coefficients == target))
                startFade(target);
        }
    }
}
}
