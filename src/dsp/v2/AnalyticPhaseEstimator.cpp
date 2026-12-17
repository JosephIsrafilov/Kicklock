#include "AnalyticPhaseEstimator.h"
#include "DspMath.h"

namespace kicklock::v2
{
void AnalyticPhaseEstimator::LowPass::prepare(double rate, double cutoffHz) noexcept
{
    const double w = 2 * detail::pi * std::min(cutoffHz, rate * 0.45) / rate;
    const double cosine = std::cos(w);
    constexpr std::array qualities {0.541196100146197, 1.306562964876377};
    for (std::size_t i = 0; i < sections.size(); ++i)
    {
        const double alpha = std::sin(w) / (2 * qualities[i]);
        const double norm = 1 / (1 + alpha);
        const double b = (1 - cosine) * 0.5 * norm;
        sections[i] = { b, 2 * b, b, -2 * cosine * norm, (1 - alpha) * norm, 0, 0 };
    }
}

double AnalyticPhaseEstimator::LowPass::process(double input) noexcept
{
    for (auto& section : sections)
    {
        const double output = section.b0 * input + section.z1;
        section.z1 = section.b1 * input - section.a1 * output + section.z2;
        section.z2 = section.b2 * input - section.a2 * output;
        input = output;
    }
    return input;
}

void AnalyticPhaseEstimator::Accumulator::add(double kick, double i, double q, double w) noexcept
{
    c += w * kick * i;
    s -= w * kick * q;
    kickEnergy += w * kick * kick;
    bassEnergy += w * i * i;
    weight += w;
}

void AnalyticPhaseEstimator::Accumulator::follow(double kick, double i, double q, double alpha) noexcept
{
    c += alpha * (kick * i - c);
    s += alpha * (-kick * q - s);
    kickEnergy += alpha * (kick * kick - kickEnergy);
    bassEnergy += alpha * (i * i - bassEnergy);
    weight += alpha * (1 - weight);
}

AnalyticPhaseEstimator::Result AnalyticPhaseEstimator::evaluate(const Accumulator& sums, bool wasInverted) noexcept
{
    constexpr double minimumMeanSquare = 0.000003162277660168379;
    const double norm = std::sqrt(sums.kickEnergy * sums.bassEnergy + 1e-12);
    const double coherence = std::hypot(sums.c, sums.s) / norm;
    const double signedCorrelation = sums.c / norm;
    return { std::atan2(sums.s, sums.c), coherence, 60,
             sums.weight > 0 && sums.kickEnergy >= sums.weight * minimumMeanSquare
                && sums.bassEnergy >= sums.weight * minimumMeanSquare && coherence >= 0.15,
             signedCorrelation < -0.05 || (wasInverted && signedCorrelation <= 0.05) };
}

void AnalyticPhaseEstimator::prepare(double sampleRate, int envelopeDelaySamples)
{
    envelopeDelay = std::max(0, envelopeDelaySamples);
    rate = std::isfinite(sampleRate) && sampleRate > 80 ? sampleRate : 48000;
    // Inputs are already 4th-order Butterworth low-passed at or below 200 Hz (<-90 dB at 3 kHz),
    // so decimating to ~6 kHz keeps exact low-end phase while shrinking FFT cost ~30x.
    decimFactor = std::max(1, static_cast<int>(std::floor(rate / 6000.0)));
    effectiveRate = rate / decimFactor;
    historySize = kFftSize * decimFactor;

    for (int i = 0; i < kFftSize; ++i)
        reversed[i] = i == 0 ? 0 : (reversed[i / 2] >> 1) | ((i & 1) * (kFftSize / 2));
    for (int i = 0; i < kFftSize / 2; ++i)
        roots[i] = std::polar(1.0, -2 * detail::pi * i / kFftSize);
}

void AnalyticPhaseEstimator::transform(bool inverse) noexcept
{
    for (int i = 0; i < kFftSize; ++i)
        if (reversed[i] > i)
            std::swap(work[i], work[reversed[i]]);
    for (int width = 2; width <= kFftSize; width *= 2)
        for (int start = 0; start < kFftSize; start += width)
            for (int i = 0; i < width / 2; ++i)
            {
                const auto root = roots[i * (kFftSize / width)];
                const auto even = work[start + i];
                const auto odd = work[start + i + width / 2] * (inverse ? std::conj(root) : root);
                work[start + i] = even + odd;
                work[start + i + width / 2] = even - odd;
            }
    if (inverse)
        for (auto& value : work)
            value *= (1.0 / kFftSize);
}

AnalyticPhaseEstimator::Result AnalyticPhaseEstimator::lookahead(std::span<const double> kick,
    std::span<const double> bass, int first, int count, int hannOffset, int hannWidth,
    bool wasInverted, Accumulator& sums, int attackStart, int attackCount) noexcept
{
    sums = {};
    if (count < 2 || hannWidth < 2 || hannOffset < 0 || hannOffset > hannWidth - count
        || first < 0 || first > historySize - count
        || static_cast<int>(kick.size()) != historySize || static_cast<int>(bass.size()) != historySize)
        return {};

    // A fresh bass note needs the early cycles. Only compensate the
    // envelope lag fully when the bass was already sustained at onset.
    int delay = envelopeDelay;
    const int probe = 4 * envelopeDelay;
    if (probe > 0 && attackStart >= probe && attackStart <= historySize - probe)
    {
        double before = 0, after = 0;
        for (int n = 0; n < probe; n += decimFactor)
        {
            const double prev = bass[attackStart - probe + n];
            const double next = bass[attackStart + n];
            before += prev * prev;
            after += next * next;
        }
        // Fade in compensation up to a pre-hit RMS half the post-hit RMS.
        delay = static_cast<int>(std::lround(envelopeDelay *
            std::min(1.0, 4 * before / std::max(after, 1e-12))));
    }
    const auto weight = [hannOffset, hannWidth, delay](int index) noexcept
    {
        const int i = std::max(0, index - delay);
        return detail::raisedCosine(2.0 * (i + hannOffset) / (hannWidth - 1));
    };

    // Align decimation phase to the exact end of the requested analysis window.
    const int phaseOffset = (first + count - 1) % decimFactor;
    for (int d = 0; d < kFftSize; ++d)
        work[d] = bass[d * decimFactor + phaseOffset];

    transform(false);
    for (int bin = 1; bin < kFftSize / 2; ++bin)
    {
        work[bin] *= 2;
        work[kFftSize - bin] = {};
    }
    transform(true);

    const int windowEnd = first + count;
    for (int d = 0; d < kFftSize; ++d)
    {
        const int fullIdx = d * decimFactor + phaseOffset;
        if (fullIdx < first || fullIdx >= windowEnd)
            continue;
        const double w = weight(fullIdx - first);
        sums.add(kick[fullIdx], bass[fullIdx], work[d].imag(), w);
    }

    auto result = evaluate(sums, wasInverted);
    if (!result.valid)
        return result;

    if (attackStart >= 0 && attackCount > decimFactor
        && attackStart + attackCount <= historySize)
    {
        // Compare the normal optimized angle with leaving the attack untouched.
        // Use the same analytic reconstruction, but a separate 15 ms probe.
        // A less coherent body is a weaker reason to sacrifice the transient.
        double dry = 0, wet = 0;
        const auto c = std::cos(result.radians), s = std::sin(result.radians);
        for (int d = 0; d < kFftSize; ++d)
        {
            const int n = d * decimFactor + phaseOffset;
            if (n < attackStart || n >= attackStart + attackCount)
                continue;
            const auto drySum = kick[n] + bass[n];
            const auto wetSum = kick[n] + c * bass[n] - s * work[d].imag();
            dry += drySum * drySum;
            wet += wetSum * wetSum;
        }
        const double bodyDry = sums.kickEnergy + sums.bassEnergy + 2 * sums.c;
        const double bodyWet = sums.kickEnergy + sums.bassEnergy + 2 * (c * sums.c + s * sums.s);
        const bool strongBody = result.coherence >= 0.8 && wet < 0.63 * dry
            && bodyWet > 1.25 * std::max(bodyDry, 1e-9);
        const bool weakBody = result.coherence < 0.5 && wet < 0.79 * dry && bodyWet > bodyDry;
        result.protectAttack = dry > 1e-6 && (strongBody || weakBody);
    }

    work.fill(Complex {});
    int outIdx = 0;
    for (int d = 0; d < kFftSize && outIdx < kFftSize; ++d)
    {
        const int fullIdx = d * decimFactor + phaseOffset;
        if (fullIdx < first || fullIdx >= windowEnd)
            continue;
        work[outIdx++] = bass[fullIdx] * weight(fullIdx - first);
    }
    transform(false);

    const auto energy = [&](int bin) noexcept { return std::norm(work[bin]); };
    const int low = std::max(1, static_cast<int>(std::floor(35.0 * kFftSize / effectiveRate)));
    const int high = std::min(kFftSize / 2 - 2, static_cast<int>(std::ceil(120.0 * kFftSize / effectiveRate)));
    int peak = low;
    for (int bin = low + 1; bin <= high; ++bin)
        if (energy(bin) > energy(peak))
            peak = bin;
    if (energy(peak) > 1e-12)
    {
        const double left = std::log(energy(peak - 1) + 1e-20);
        const double center = std::log(energy(peak) + 1e-20);
        const double right = std::log(energy(peak + 1) + 1e-20);
        const double curvature = left - 2 * center + right;
        const double offset = curvature < -1e-12 ? std::clamp(0.5 * (left - right) / curvature, -0.5, 0.5) : 0;
        result.dominantHz = std::clamp((peak + offset) * effectiveRate / kFftSize, 35.0, 120.0);
    }
    return result;
}
}
