#include "DualBranchCrossfader.h"
#include "EllipticHilbertIIR.h"
#include "LinearPhaseHilbertFIR.h"
#include "SubTaperAllPass.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <new>
#include <numbers>
#include <string_view>
#include <vector>
#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace
{
thread_local std::size_t* allocationCounter = nullptr;

void countAllocation() noexcept
{
    if (allocationCounter != nullptr)
        ++*allocationCounter;
}

struct AllocationGuard
{
    explicit AllocationGuard(std::size_t& count) noexcept { allocationCounter = &count; }
    ~AllocationGuard() { allocationCounter = nullptr; }
};
}

void* operator new(std::size_t size)
{
    countAllocation();
    if (auto* memory = std::malloc(std::max(std::size_t{1}, size)))
        return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

void* operator new(std::size_t size, std::align_val_t alignment)
{
    countAllocation();
    const auto align = static_cast<std::size_t>(alignment);
    size = std::max(size, align);
#ifdef _MSC_VER
    void* memory = _aligned_malloc(size, align);
#else
    void* memory = std::aligned_alloc(align, ((size + align - 1) / align) * align);
#endif
    if (memory != nullptr)
        return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size, std::align_val_t a) { return ::operator new(size, a); }
void operator delete(void* p, std::align_val_t) noexcept
{
#ifdef _MSC_VER
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void* p, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete(void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete[](void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }

namespace
{
using namespace kicklock::v2;
constexpr double pi = std::numbers::pi;
constexpr double fs = 48000;
constexpr std::array blocks {1, 16, 63, 64, 128, 512, 1024};
int failures = 0;

void check(bool passed, std::string_view label)
{
    if (!passed)
    {
        std::cerr << "FAIL " << label << '\n';
        ++failures;
    }
}

double db(double magnitude) { return 20 * std::log10(magnitude); }
double degrees(double radians) { return radians * 180 / pi; }

double phaseError(std::complex<double> measured, double expectedDegrees)
{
    return std::abs(std::remainder(degrees(std::arg(measured)) - expectedDegrees, 360.0));
}

template <typename T>
std::complex<double> response(const std::vector<T>& x, double hz, double rate)
{
    const auto step = std::polar(1.0, -2 * pi * hz / rate);
    std::complex<double> phase {1, 0};
    std::complex<double> sum {};
    for (const auto sample : x)
    {
        sum += static_cast<double>(sample) * phase;
        phase *= step;
    }
    return sum;
}

template <typename T>
std::vector<std::complex<float>> spectrum(const std::vector<T>& x, int order)
{
    juce::dsp::FFT fft(order);
    std::vector<std::complex<float>> input(static_cast<std::size_t>(fft.getSize()));
    std::vector<std::complex<float>> output(input.size());
    std::copy(x.begin(), x.end(), input.begin());
    fft.perform(input.data(), output.data(), false);
    output.resize(output.size() / 2 + 1);
    return output;
}

template <typename Measure>
void sweep(int order, double rate, double low, double high, Measure measure)
{
    const double spacing = rate / (1 << order);
    for (int bin = static_cast<int>(std::ceil(low / spacing)); bin * spacing <= high; ++bin)
        measure(bin, bin * spacing);
}

struct Stereo
{
    explicit Stereo(int size) : left(size), right(size) {}
    std::vector<float> left, right;

    void fill()
    {
        for (std::size_t i = 0; i < left.size(); ++i)
        {
            left[i] = static_cast<float>(0.7 * std::sin(i * 0.15) + 0.2 * std::cos(i * 0.003));
            right[i] = static_cast<float>(0.6 * std::cos(i * 0.23) - 0.15 * std::sin(i * 0.005));
        }
    }
};

double maxDifference(const Stereo& a, const Stereo& b)
{
    double error = 0;
    for (std::size_t i = 0; i < a.left.size(); ++i)
        error = std::max({ error, std::abs(double(a.left[i]) - b.left[i]),
                          std::abs(double(a.right[i]) - b.right[i]) });
    return error;
}

void testConvolver()
{
    constexpr int frames = 2710;
    std::array<float, 530> impulse {};
    impulse[0] = 0.5f;
    impulse[127] = -0.3f;
    impulse[128] = 0.4f;
    for (std::size_t i = 129; i < impulse.size(); ++i)
        impulse[i] = static_cast<float>(std::cos(i * 0.35) / (i + 1));
    Stereo input(frames), expected(frames), baseline(frames), actual(frames);
    input.fill();
    for (int i = 0; i < frames; ++i)
        for (std::size_t tap = 0; tap < impulse.size() && tap <= static_cast<std::size_t>(i); ++tap)
        {
            expected.left[i] += impulse[tap] * input.left[i - tap];
            expected.right[i] += impulse[tap] * input.right[i - tap];
        }
    ZeroLatencyPartitionedConvolver filter;
    filter.prepare(2, impulse);
    double oracleError = 0;
    double chunkError = 0;
    for (int block : blocks)
    {
        filter.reset();
        for (int offset = 0; offset < frames; offset += block)
        {
            const float* in[] {input.left.data() + offset, input.right.data() + offset};
            float* out[] {actual.left.data() + offset, actual.right.data() + offset};
            filter.process(in, out, std::min(block, frames - offset));
        }
        if (block == 1)
            baseline = actual;
        oracleError = std::max(oracleError, maxDifference(actual, expected));
        chunkError = std::max(chunkError, maxDifference(actual, baseline));
    }
    check(filter.getLatencySamples() == 0 && actual.left[0] == expected.left[0], "Convolver zero latency");
    check(oracleError < 1e-5 && chunkError == 0, "Convolver direct oracle and all host partitions");
    // Change the reserve at a non-partition boundary after enough input
    // to fill the shared FDL. The new output must already have that history.
    filter.prepare(1, impulse, true);
    std::array<float, 530> replacement {};
    replacement.back() = 1;
    constexpr int switchAt = 711;
    double historyError = 0;
    for (int i = 0; i < frames; ++i)
    {
        if (i == switchAt)
            filter.replaceKernel(1, replacement);
        float reserve = 0;
        filter.processSample(0, input.left[i], &reserve);
        if (i >= switchAt)
            historyError = std::max(historyError, std::abs(double(reserve) - input.left[i - 529]));
    }
    check(historyError < 1e-5, "Convolver reserve receives pre-switch history");
    std::cout << "Convolver shared_FDL_error=" << historyError << '\n';
    std::cout << "Convolver delay=" << filter.getLatencySamples() << " oracle_error=" << oracleError
              << " block_error=" << chunkError << '\n';
}

void testFir()
{
    constexpr int length = 4097;
    constexpr int order = 18;
    LinearPhaseHilbertFIR filter;
    filter.prepare(fs, 1);
    std::vector<float> input(length), i(length), q(length);
    input.front() = 1;
    const float* in[] {input.data()};
    float* ip[] {i.data()};
    float* qp[] {q.data()};
    filter.process(in, ip, qp, length);
    const auto iFft = spectrum(i, order);
    const auto qFft = spectrum(q, order);
    const double edge = db(std::abs(response(q, 20, fs)));
    double ripple = 0;
    double phase = 0;
    const auto measure = [&](std::complex<double> a, std::complex<double> b, double hz)
    {
        if (hz >= 25)
            ripple = std::max(ripple, std::abs(db(std::abs(b))));
        phase = std::max(phase, phaseError(b / a, -90));
    };
    sweep(order, fs, 20, 20000, [&](int bin, double hz) { measure(iFft[bin], qFft[bin], hz); });
    for (double hz : {20., 25., 20000.})
        measure(response(i, hz, fs), response(q, hz, fs), hz);

    check(filter.getLatencySamples() == 2048 && i[2048] == 1
           && std::count(i.begin(), i.end(), 0.0f) == length - 1, "FIR exact I delay");
    check(std::abs(edge) <= 0.15 && ripple <= 0.02 && phase <= 0.1, "FIR passband and quadrature");
    for (const auto [rate, delay] : { std::pair{96000., 4096}, {96001., 8192} })
    {
        filter.prepare(rate, 1);
        check(filter.getLatencySamples() == delay, "FIR higher-rate delay tier");
    }

    constexpr int frames = 10965;
    filter.prepare(fs, 2);
    Stereo source(frames), actualI(frames), actualQ(frames), baselineI(frames), baselineQ(frames);
    source.fill();
    double chunkError = 0;
    for (int block : blocks)
    {
        filter.reset();
        for (int offset = 0; offset < frames; offset += block)
        {
            const float* x[] {source.left.data() + offset, source.right.data() + offset};
            float* a[] {actualI.left.data() + offset, actualI.right.data() + offset};
            float* b[] {actualQ.left.data() + offset, actualQ.right.data() + offset};
            filter.process(x, a, b, std::min(block, frames - offset));
        }
        if (block == 1)
        {
            baselineI = actualI;
            baselineQ = actualQ;
        }
        chunkError = std::max({chunkError, maxDifference(actualI, baselineI), maxDifference(actualQ, baselineQ)});
    }
    check(chunkError < 1e-5, "FIR all host partitions");
    std::cout << "Hilbert FIR delay=2048 edge_dB=" << edge << " max_ripple_dB=" << ripple
              << " max_phase_deg=" << phase << " block_error=" << chunkError << '\n';
}

void testIir()
{
    constexpr int order = 18;
    constexpr int frames = 1 << order;
    EllipticHilbertIIR filter;
    std::vector<double> input(frames), i(frames), q(frames);
    input.front() = 1;
    const double* in[] {input.data()};
    double* ip[] {i.data()};
    double* qp[] {q.data()};
    for (double rate : {44100., 48000., 88200., 96000., 176400., 192000.})
    {
        filter.prepare(rate, 1);
        filter.process(in, ip, qp, frames);
        const auto iFft = spectrum(i, order);
        const auto qFft = spectrum(q, order);
        double ripple = 0;
        double phase = 0;
        const auto measure = [&](std::complex<double> a, std::complex<double> b)
        {
            ripple = std::max({ripple, std::abs(db(std::abs(a))), std::abs(db(std::abs(b)))});
            phase = std::max(phase, phaseError(b / a, 90));
        };
        sweep(order, rate, 20, rate / 2 - 20, [&](int bin, double) { measure(iFft[bin], qFft[bin]); });
        for (double hz : {20., rate / 2 - 20})
            measure(response(i, hz, rate), response(q, hz, rate));

        check(filter.getLatencySamples() == 0 && i[0] == 0 && q[0] > 0, "IIR zero buffering and direct Q");
        check(ripple < 0.02 && phase < 0.15, "IIR orthogonality and magnitude");
        std::cout << "Hilbert IIR fs=" << rate << " delay=0 max_ripple_dB=" << ripple
                  << " max_phase_deg=" << phase << '\n';
    }
}

void testSubTaper()
{
    constexpr int order = 18;
    constexpr int frames = 32768;
    std::vector<float> input(frames), output(frames);
    input.front() = 1;
    const float* in[] {input.data()};
    float* out[] {output.data()};
    SubTaperAllPassFIR filter;
    for (double angle : {90., 180.})
    {
        filter.prepare(fs, 1, angle * pi / 180);
        filter.process(in, out, frames);
        const auto fft = spectrum(output, order);
        double ripple = 0;
        double subPhase = 0;
        double treblePhase = 0;
        const auto measure = [&](std::complex<double> value, double hz)
        {
            ripple = std::max(ripple, std::abs(db(std::abs(value))));
            const auto centered = value * std::polar(1.0, 2 * pi * hz * filter.getLatencySamples() / fs);
            if (hz >= 40 && hz <= 100)
                subPhase = std::max(subPhase, phaseError(centered, angle));
            if (hz >= 400)
                treblePhase = std::max(treblePhase, phaseError(centered, 0));
        };
        sweep(order, fs, 20, 20000, [&](int bin, double hz) { measure(fft[bin], hz); });
        for (double hz : {20., 40., 100., 400., 20000.})
            measure(response(output, hz, fs), hz);
        check(filter.getLatencySamples() == 4096, "Sub Taper FIR delay");
        check(ripple < 0.15 && subPhase < 2 && treblePhase < 2, "Sub Taper FIR magnitude and phase");
        std::cout << "Sub Taper FIR angle=" << angle << " delay=" << filter.getLatencySamples()
                  << " max_ripple_dB=" << ripple << " sub_phase_error_deg=" << subPhase
                  << " treble_phase_error_deg=" << treblePhase << '\n';
    }

    std::vector<double> liveInput(1 << order), liveOutput(liveInput.size());
    liveInput.front() = 1;
    const double* lin[] {liveInput.data()};
    double* lout[] {liveOutput.data()};
    LiveSubTaperAllPass live;
    double ripple = 0;
    double phase = 0;
    for (double angle : {-179., -90., -1., 0., 1., 90., 179., 180.})
    {
        live.prepare(fs, 1, angle * pi / 180);
        live.process(lin, lout, static_cast<int>(liveInput.size()));
        auto fft = spectrum(liveOutput, order);
        for (const auto bin : fft)
            ripple = std::max(ripple, std::abs(db(std::abs(bin))));
        phase = std::max(phase, phaseError(response(liveOutput, 60, fs), angle));
        check(liveOutput.front() != 0, "Live Sub Taper direct response");
    }
    check(live.getLatencySamples() == 0 && ripple < 0.01 && phase < 0.01, "Live Sub Taper magnitude and reference phase");
    std::cout << "Live Sub Taper delay=0 max_ripple_dB=" << ripple << " ref_phase_error_deg=" << phase << '\n';
}

double highBandDbfs(const std::vector<float>& output)
{
    // Hann taper suppresses measurement-boundary leakage. Its value is almost
    // one throughout the transition being measured.
    auto windowed = output;
    for (std::size_t i = 0; i < output.size(); ++i)
        windowed[i] *= static_cast<float>(0.5 * (1 - std::cos(2 * pi * i / (output.size() - 1))));
    constexpr int order = 16;
    const auto fft = spectrum(windowed, order);
    double energy = 0;
    for (int bin = static_cast<int>(500 / (fs / (1 << order))) + 1; bin < (1 << (order - 1)); ++bin)
        energy += 2 * std::norm(fft[bin]);
    energy += std::norm(fft.back());
    return db(std::sqrt(energy / ((1 << order) * static_cast<double>(output.size()))));
}

void testCrossfader()
{
    constexpr int frames = 48000;
    constexpr int start = 23712;
    constexpr int retrigger = start + 240;
    std::vector<float> i(frames), q(frames), output(frames), reference(frames);
    const double step = 2 * pi * 55 / fs;
    for (int frame = 0; frame < frames; ++frame)
    {
        i[frame] = static_cast<float>(std::cos(step * frame));
        q[frame] = static_cast<float>(std::sin(step * frame));
    }
    DualBranchCrossfader fade;
    fade.prepare(fs, 1);
    const auto render = [&](int from, int to, std::vector<float>& destination, bool light = false)
    {
        const float* ip[] {i.data() + from};
        const float* qp[] {q.data() + from};
        float* out[] {destination.data() + from};
        fade.process(ip, light ? nullptr : qp, out, to - from);
    };

    render(0, start, reference);
    fade.setPhase(pi);
    render(start, frames, reference);
    const double hf = highBandDbfs(reference);
    double branchFrequencyError = 0;
    for (int frame = start + 1; frame <= start + 576; ++frame)
    {
        const std::complex<double> iq {i[frame], q[frame]};
        const std::complex<double> previous {i[frame - 1], q[frame - 1]};
        for (const double gain : {1.0, -1.0})
            branchFrequencyError = std::max(branchFrequencyError,
                std::abs(std::arg((gain * iq) / (gain * previous)) * fs / (2 * pi) - 55));
    }

    double mixError = 0;
    for (int offset = 0; offset <= 576; ++offset)
    {
        const double expected = i[start + offset] * std::cos(pi * offset / 576);
        mixError = std::max(mixError, std::abs(reference[start + offset] - expected));
    }
    fade.reset();
    render(0, start, output);
    fade.setPhase(pi);
    render(start, retrigger, output);
    fade.setPhase(-pi / 2);
    render(retrigger, frames, output);
    const double stepError = std::abs(output[retrigger] - reference[retrigger]);
    const double derivativeError = std::abs((output[retrigger + 1] - output[retrigger])
                                          - (reference[retrigger + 1] - reference[retrigger]));
    const double retargetHf = highBandDbfs(output);
    check(output[retrigger + 576] == q[retrigger + 576], "FULL rotation combines I and Q");

    fade.reset(pi, DualBranchCrossfader::Mode::light);
    render(0, 8, output, true);
    for (int frame = 0; frame < 8; ++frame)
        check(output[frame] == -i[frame], "LIGHT ignores quadrature and inverts I");

    check(hf < -52 && retargetHf < -52 && mixError < 1e-6, "Crossfader raised cosine and high-band energy");
    check(branchFrequencyError < 0.001, "Crossfader frozen branch frequency");
    check(stepError < 1e-7 && derivativeError < 3e-5, "Crossfader retrigger value and slope");
    std::cout << "Crossfader length_samples=576 high_band_dBFS=" << hf
              << " retrigger_high_band_dBFS=" << retargetHf
              << " branch_frequency_error_Hz=" << branchFrequencyError
              << " mix_error=" << mixError << " retrigger_value_error=" << stepError
              << " retrigger_forward_difference_error=" << derivativeError << '\n';
}

template <typename T, typename Render>
void realtime(std::string_view label, const std::array<T, 1024>& left, const std::array<T, 1024>& right,
              Render render, bool hasQuadrature = false)
{
    std::array<T, 1024> outL {}, outR {}, qL {}, qR {};
    const T* input[] {left.data(), right.data()};
    T* output[] {outL.data(), outR.data()};
    T* quadrature[] {qL.data(), qR.data()};
    std::size_t allocated = 0;
    int nonFinite = 0;
    for (const int block : blocks)
    {
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            {
                AllocationGuard scope(allocated);
                render(input, output, quadrature, block);
            }
            for (int i = 0; i < block; ++i)
            {
                nonFinite += !std::isfinite(outL[i]) + !std::isfinite(outR[i]);
                if (hasQuadrature)
                    nonFinite += !std::isfinite(qL[i]) + !std::isfinite(qR[i]);
            }
        }
    }
    check(allocated == 0 && nonFinite == 0, label);
    std::cout << "RT " << label << " allocations=" << allocated << " nonfinite=" << nonFinite << '\n';
}

void testRealtime()
{
    std::array<float, 1024> left {}, right {};
    std::array<double, 1024> leftDouble {}, rightDouble {};
    for (std::size_t i = 0; i < left.size(); ++i)
    {
        leftDouble[i] = left[i] = static_cast<float>(std::sin(i * 0.17));
        rightDouble[i] = right[i] = static_cast<float>(std::cos(i * 0.071));
    }

    ZeroLatencyPartitionedConvolver convolver;
    convolver.prepare(2, left);
    realtime("Convolver", left, right, [&](auto in, auto out, auto, int frames) { convolver.process(in, out, frames); });

    LinearPhaseHilbertFIR fir;
    fir.prepare(fs, 2);
    realtime("Hilbert FIR", left, right, [&](auto in, auto out, auto q, int frames) { fir.process(in, out, q, frames); }, true);

    EllipticHilbertIIR iir;
    iir.prepare(192000, 2);
    realtime("Hilbert IIR", leftDouble, rightDouble, [&](auto in, auto out, auto q, int frames) { iir.process(in, out, q, frames); }, true);

    SubTaperAllPassFIR sub;
    sub.prepare(fs, 2);
    sub.setPhase(pi / 2);
    realtime("Sub Taper FIR", left, right, [&](auto in, auto out, auto, int frames) { sub.process(in, out, frames); });

    LiveSubTaperAllPass live;
    live.prepare(fs, 2);
    live.setPhase(pi / 2);
    realtime("Sub Taper Live", leftDouble, rightDouble, [&](auto in, auto out, auto, int frames) { live.process(in, out, frames); });

    DualBranchCrossfader crossfader;
    crossfader.prepare(fs, 2);
    crossfader.setPhase(pi);
    realtime("Crossfader", left, right, [&](auto in, auto out, auto, int frames) { crossfader.process(in, in, out, frames); });
}
}

int main()
{
    std::cout << std::fixed << std::setprecision(9);
    testConvolver();
    testFir();
    testIir();
    testSubTaper();
    testCrossfader();
    testRealtime();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
