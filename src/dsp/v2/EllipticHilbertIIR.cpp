#include "EllipticHilbertIIR.h"
#include "DspMath.h"

namespace kicklock::v2
{
namespace
{
double agm(double a, double b) noexcept
{
    for (int i = 0; i < 16; ++i)
    {
        const double arithmetic = (a + b) * 0.5;
        b = std::sqrt(a * b);
        a = arithmetic;
    }
    return a;
}

// HIIR PolyphaseIir2Designer fixed-order elliptic construction (Laurent de Soras).
// Evaluate its nome via the arithmetic-geometric mean and its theta sums directly.
double ellipticCoefficient(double angle, double modulus, double nome) noexcept
{
    double numerator = 0;
    double denominator = 0.5;
    for (int i = 0; i < 32; ++i)
    {
        const double sign = (i % 2 == 0) ? 1 : -1;
        numerator += sign * std::pow(nome, i * (i + 1)) * std::sin((2 * i + 1) * angle);
        if (i != 0)
            denominator += sign * std::pow(nome, i * i) * std::cos(2 * i * angle);
    }

    const double w = std::pow(nome, 0.25) * numerator / denominator;
    const double squared = w * w;
    const double x = std::sqrt(std::max(0.0, (1 - squared * modulus) * (1 - squared / modulus)))
                   / (1 + squared);
    return std::min(std::nextafter(1.0, 0.0), (1 - x) / (1 + x));
}
}

void EllipticHilbertIIR::prepare(double rate, int count, bool highOrder) noexcept
{
    channels = std::clamp(count, 1, 2);
    reset();
    if (! std::isfinite(rate) || rate <= 80)
        rate = 48000;
    sections = highOrder || rate > 96000 ? 8 : 6;
    if (!highOrder && rate == 44100)
    {
        delayed = {0.272992641479, 0.673854962629, 0.883921953542, 0.962232723320, 0.988594047090, 0.998326154770};
        direct = {0.079536029802, 0.491666320037, 0.802075602754, 0.933321691274, 0.978922022647, 0.994410910614};
    }
    else if (!highOrder && rate == 48000)
    {
        delayed = {0.278148511568, 0.681052278146, 0.888277789698, 0.964179085222, 0.989317059235, 0.998443570886};
        direct = {0.081303847638, 0.498889599178, 0.808001781508, 0.936304407828, 0.980141171350, 0.994789297981};
    }
    else if (!highOrder && rate == 96000)
    {
        delayed = {0.320637658008, 0.735375629026, 0.918558110618, 0.976817639622, 0.993766749606, 0.999145505698};
        direct = {0.096350244413, 0.555922161155, 0.850851868405, 0.956310876495, 0.987831511235, 0.997075114730};
    }
    else
    {
        // The half-band transition straddles its midpoint. In the Hilbert
        // pair it leaves 20 Hz on each end of the usable response.
        const double transition = std::max(40.0 / rate, 1e-12);
        const double tangent = std::tan((1 - 2 * transition) * detail::pi / 4);
        const double modulus = tangent * tangent;
        const double nome = std::exp(-detail::pi * agm(1, std::sqrt(1 - modulus * modulus)) / agm(1, modulus));
        const int order = 4 * sections + 1;
        for (int section = 0; section < sections; ++section)
        {
            direct[section] = ellipticCoefficient((2 * section + 1) * detail::pi / order, modulus, nome);
            delayed[section] = ellipticCoefficient((2 * section + 2) * detail::pi / order, modulus, nome);
        }
    }
}

void EllipticHilbertIIR::reset() noexcept
{
    state = {};
}

double EllipticHilbertIIR::Section::process(double input, double coefficient, int parity) noexcept
{
    const double output = coefficient * (input + y[parity]) - x[parity];
    x[parity] = input;
    return y[parity] = output;
}

void EllipticHilbertIIR::process(const double* const* input, double* const* inPhase,
                               double* const* quadrature, int frames) noexcept
{
    for (int ch = 0; ch < channels; ++ch)
    {
        auto& channel = state[ch];
        for (int i = 0; i < frames; ++i)
        {
            double a = input[ch][i];
            double b = a;
            for (int section = 0; section < sections; ++section)
            {
                a = channel.delayed[section].process(a, delayed[section], channel.parity);
                b = channel.direct[section].process(b, direct[section], channel.parity);
            }
            inPhase[ch][i] = channel.previous;
            quadrature[ch][i] = -b;
            channel.previous = a;
            channel.parity ^= 1;
        }
    }
}
}
