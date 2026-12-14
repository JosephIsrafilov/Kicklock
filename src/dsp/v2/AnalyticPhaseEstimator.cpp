#include "AnalyticPhaseEstimator.h"
#include "DspMath.h"

namespace kicklock::v2
{
void AnalyticPhaseEstimator::LowPass::prepare(double rate) noexcept
{
    const double w = 2 * detail::pi * std::min(200.0, rate * 0.45) / rate;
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

void AnalyticPhaseEstimator::Energy16::add(double kick, double i, double q, double weight) noexcept
{
    terms.add(kick, i, q, weight);
    qq += weight * q * q;
    iq += weight * i * q;
}

AnalyticPhaseEstimator::Result AnalyticPhaseEstimator::Energy16::best(
    const std::array<Energy16, 2>& sums, int channels) noexcept
{
    Result result;
    double bestScore = -1;
    for (int ch = 0; ch < channels; ++ch)
    {
        const auto& t = sums[ch].terms;
        if (t.kickEnergy > t.weight * 1e-12 && t.bassEnergy > t.weight * 1e-12)
        {
            result.valid = true;
            result.coherence = std::max(result.coherence, evaluate(t, false).coherence);
        }
    }
    if (!result.valid) return result;

    // Expand the weighted energy of kick + I*cos(angle) - Q*sin(angle).
    // Add channel magnitudes, not waveforms: opposite stereo phases must not null.
    for (int j = 0; j < 16; ++j)
    {
        const double angle = j * detail::pi / 8;
        const double c = std::cos(angle), s = std::sin(angle);
        double score = 0;
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto& t = sums[ch].terms;
            const double power = t.kickEnergy + c * c * t.bassEnergy + s * s * sums[ch].qq
                               + 2 * (c * t.c + s * t.s - c * s * sums[ch].iq);
            score += std::sqrt(std::max(0.0, power));
        }
        if (score > bestScore)
        {
            bestScore = score;
            result.radians = std::remainder(angle, 2 * detail::pi);
        }
    }
    return result;
}

void AnalyticPhaseEstimator::prepare(double sampleRate)
{
    rate = sampleRate;
    int size = 4096;
    while (size < std::ceil(rate * (4096.0 / 48000)))
        size *= 2;
    work.resize(size);
    roots.resize(size / 2);
    reversed.resize(size);
    for (int i = 0; i < size; ++i)
        reversed[i] = i == 0 ? 0 : (reversed[i / 2] >> 1) | ((i & 1) * (size / 2));
    for (int i = 0; i < size / 2; ++i)
        roots[i] = std::polar(1.0, -2 * detail::pi * i / size);
}

void AnalyticPhaseEstimator::transform(bool inverse) noexcept
{
    const int size = getTransformSize();
    for (int i = 0; i < size; ++i)
        if (reversed[i] > i)
            std::swap(work[i], work[reversed[i]]);
    for (int width = 2; width <= size; width *= 2)
        for (int start = 0; start < size; start += width)
            for (int i = 0; i < width / 2; ++i)
            {
                const auto root = roots[i * (size / width)];
                const auto even = work[start + i];
                const auto odd = work[start + i + width / 2] * (inverse ? std::conj(root) : root);
                work[start + i] = even + odd;
                work[start + i + width / 2] = even - odd;
            }
    if (inverse)
        for (auto& value : work)
            value /= size;
}

AnalyticPhaseEstimator::Result AnalyticPhaseEstimator::lookahead(std::span<const double> kick,
    std::span<const double> bass, int first, int count, int hannOffset, int hannWidth,
    bool wasInverted, Accumulator& sums, int bodySamples) noexcept
{
    sums = {};
    const int size = getTransformSize();
    if (count < 2 || hannWidth < 2 || hannOffset < 0 || hannOffset > hannWidth - count || first < 0 || first > size - count
        || static_cast<int>(kick.size()) != size || static_cast<int>(bass.size()) != size)
        return {};
    const auto weight = [hannOffset, hannWidth](int i)
    {
        return detail::raisedCosine(2.0 * (i + hannOffset) / (hannWidth - 1));
    };
    std::copy(bass.begin(), bass.end(), work.begin());
    transform(false);
    for (int bin = 1; bin < size / 2; ++bin)
    {
        work[bin] *= 2;
        work[size - bin] = {};
    }
    transform(true);
    for (int i = 0; i < count; ++i)
    {
        const double w = weight(i);
        sums.add(kick[first + i], bass[first + i], work[first + i].imag(), w);
    }

    if (bodySamples > 0 && bodySamples <= size)
    {
        // Score constructive interference, not bass loudness. Reject angles
        // that help the target window by sacrificing the body of the hit.
        Accumulator body;
        for (int i = size - bodySamples; i < size; ++i)
            body.add(kick[i], bass[i], work[i].imag());
        auto decision = evaluate(body, wasInverted);
        if (!decision.valid) return decision;
        const auto power = [](const Accumulator& a, double angle)
        {
            return a.kickEnergy + a.bassEnergy + 2 * (a.c * std::cos(angle) + a.s * std::sin(angle));
        };
        const double dry = power(body, 0);
        const double target = power(sums, 0);
        // Require at least 0.5 dB improvement over unprocessed audio.
        double best = (dry + target) * std::pow(10.0, 0.05);
        decision.radians = 0;
        for (int j = 1; j < 16; ++j)
        {
            const double angle = j * detail::pi / 8;
            const double full = power(body, angle), focus = power(sums, angle);
            if (full >= dry && focus >= target && full + focus > best)
            {
                best = full + focus;
                decision.radians = std::remainder(angle, 2 * detail::pi);
            }
        }
        return decision;
    }

    auto result = evaluate(sums, wasInverted);
    if (!result.valid)
        return result;
    std::fill(work.begin(), work.end(), Complex {});
    for (int i = 0; i < count; ++i)
        work[i] = bass[first + i] * weight(i);
    transform(false);
    const auto energy = [&](int bin) { return std::norm(work[bin]); };
    const int low = std::max(1, static_cast<int>(std::floor(35 * size / rate)));
    const int high = std::min(size / 2 - 1, static_cast<int>(std::ceil(120 * size / rate)));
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
        result.dominantHz = std::clamp((peak + offset) * rate / size, 35.0, 120.0);
    }
    return result;
}
}
