#include "SubTaperAllPass.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
// Integer-order Bessel power series, evaluated only for 0 <= x <= pi.
double besselJ(int order, double x) noexcept
{
    double term = 1;
    for (int k = 1; k <= order; ++k)
        term *= x / (2 * k);
    double sum = term;
    for (int k = 1; k <= 20; ++k)
    {
        term *= -x * x / (4 * k * (order + k));
        sum += term;
    }
    return sum;
}
}

void SubTaperAllPassFIR::prepare(double sampleRate, int count, double radians, double f1, double f2, int maximumLatency)
{
    rate = sampleRate;
    channels = std::clamp(count, 1, 2);
    latency = 2 * detail::hilbertLatency(rate);
    if (maximumLatency > 0)
        latency = std::min(latency, maximumLatency);
    length = detail::fadeLength(rate, 12);
    minUpdateSamples = std::max(1, static_cast<int>(std::lround(rate * 0.004)));
    framesSinceUpdate = minUpdateSamples;
    target = desiredTarget = std::isfinite(radians) ? std::remainder(radians, 2 * detail::pi) : 0;
    setTaperRange(f1, f2);
}

void SubTaperAllPassFIR::setTaperRange(double f1, double f2)
{
    const double nyquist = rate / 2;
    f1 = std::clamp(std::isfinite(f1) ? f1 : 120.0, 0.0, nyquist);
    f2 = std::clamp(std::isfinite(f2) ? f2 : 300.0, f1, nyquist);
    int order = 0;
    const int minFftSize = std::max(4096, 4 * latency);
    while ((1 << order) < minFftSize)
        ++order;
    const juce::dsp::FFT fft(order);
    const int size = fft.getSize();
    using Complex = std::complex<float>;
    std::vector<Complex> frequency(size), time(size);
    std::vector<float> window(2 * latency + 1), kernel(window.size());
    std::vector<double> arguments(size / 2);
    for (int k = -latency; k <= latency; ++k)
        window[k + latency] = static_cast<float>(detail::kaiser(k, latency));
    for (int bin = 1; bin < size / 2; ++bin)
    {
        const double hz = bin * rate / size;
        double weight = hz <= f1 ? 1.0 : 0.0;
        if (hz > f1 && hz < f2)
            weight = 1 - detail::raisedCosine((hz - f1) / (f2 - f1));
        if (hz < 15)
            weight *= detail::raisedCosine(hz / 15);
        arguments[bin] = detail::pi * weight;
    }

    convolution.prepare(channels, kernel, true);
    constexpr std::array<Complex, 4> powers {Complex{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    for (int basis = 0; basis < ZeroLatencyPartitionedConvolver::basisSize; ++basis)
    {
        frequency[0] = frequency[size / 2] = basis == 0 ? 1.0f : 0.0f;
        for (int bin = 1; bin < size / 2; ++bin)
        {
            const auto argument = arguments[bin];
            const double magnitude = argument == 0 ? (basis == 0 ? 1.0 : 0.0)
                : (basis == 0 ? 1.0 : 2.0) * besselJ(basis, argument);
            frequency[bin] = static_cast<float>(magnitude) * powers[basis % 4];
            frequency[size - bin] = std::conj(frequency[bin]);
        }
        fft.perform(frequency.data(), time.data(), true);
        for (int k = -latency; k <= latency; ++k)
            kernel[k + latency] = window[k + latency] * time[(k + size) % size].real();
        convolution.prepareBasis(basis, kernel);
    }
    convolution.setBasisWeights(0, weightsFor(target));
    convolution.setBasisWeights(1, weightsFor(target));
    active = 0;
    position = length;
    framesSinceUpdate = minUpdateSamples;
}

SubTaperAllPassFIR::Basis SubTaperAllPassFIR::buildBasis(double rate, double f1, double f2, int maximumLatency)
{
    SubTaperAllPassFIR builder;
    builder.prepare(rate, 1, 0, f1, f2, maximumLatency);
    Basis result;
    builder.convolution.swapBasis(result);
    return result;
}

void SubTaperAllPassFIR::transitionToBasis(Basis& basis) noexcept
{
    if (position < length)
        convolution.blendKernels(active, 1 - active,
            static_cast<float>(detail::raisedCosine(static_cast<double>(position) / length)));
    convolution.swapBasis(basis);
    target = desiredTarget;
    convolution.setBasisWeights(1 - active, weightsFor(target));
    position = 0;
    framesSinceUpdate = 0;
}

SubTaperAllPassFIR::Weights SubTaperAllPassFIR::weightsFor(double radians) noexcept
{
    const auto u = static_cast<float>(radians / detail::pi);
    Weights result {1, u};
    for (std::size_t k = 2; k < result.size(); ++k)
        result[k] = 2 * u * result[k - 1] - result[k - 2];
    return result;
}

void SubTaperAllPassFIR::reset() noexcept
{
    if (position < length)
        active = 1 - active;
    position = length;
    framesSinceUpdate = minUpdateSamples;
    desiredTarget = target;
    convolution.reset();
}

void SubTaperAllPassFIR::commitPhase(double radians) noexcept
{
    target = radians;
    const int reserve = 1 - active;
    if (position < length)
        convolution.blendKernels(active, reserve,
            static_cast<float>(detail::raisedCosine(static_cast<double>(position) / length)));
    convolution.setBasisWeights(reserve, weightsFor(radians));
    position = 0;
    framesSinceUpdate = 0;
}

void SubTaperAllPassFIR::maybeApplyPendingPhase() noexcept
{
    if (desiredTarget == target)
        return;
    const double delta = std::abs(std::remainder(desiredTarget - target, 2 * detail::pi));
    // Apply immediately when settled, or throttle sweeps to ~4 ms (>=50% crossfade)
    // and >=0.004 rad while always converging to the exact resting angle.
    if (framesSinceUpdate >= minUpdateSamples && (position == length || (position >= length / 2 && delta >= 0.004)))
        commitPhase(desiredTarget);
}

void SubTaperAllPassFIR::setPhase(double radians) noexcept
{
    desiredTarget = std::isfinite(radians) ? std::remainder(radians, 2 * detail::pi) : 0;
    maybeApplyPendingPhase();
}

void SubTaperAllPassFIR::feedSampleOnly(const float* const* input) noexcept
{
    for (int ch = 0; ch < channels; ++ch)
        convolution.feedSampleOnly(ch, input[ch][0]);
    if (framesSinceUpdate < minUpdateSamples)
        ++framesSinceUpdate;
    if (position < length && ++position == length)
        active = 1 - active;
    maybeApplyPendingPhase();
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
            const float first = convolution.processSample(ch, input[ch][i], position == length ? nullptr : &second, active);
            output[ch][i] = std::lerp(first, second, alpha);
        }
        if (framesSinceUpdate < minUpdateSamples)
            ++framesSinceUpdate;
        if (position < length && ++position == length)
            active = 1 - active;
        maybeApplyPendingPhase();
    }
}

void LiveSubTaperAllPass::prepare(double sampleRate, int count, double radians, double referenceHz, double fadeMs) noexcept
{
    rate = sampleRate;
    channels = std::clamp(count, 1, 2);
    length = detail::fadeLength(rate, fadeMs);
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
