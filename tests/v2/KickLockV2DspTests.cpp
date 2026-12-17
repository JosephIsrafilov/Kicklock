#include "DualBranchCrossfader.h"
#include "EllipticHilbertIIR.h"
#include "LinearPhaseHilbertFIR.h"
#include "SubTaperAllPass.h"
#include "PhaseAlignmentEngine.h"
#include "DspMath.h"
#include <chrono>
#include <thread>
#include "PluginProcessor.h"
#include "../audio/AudioFixtureGenerators.h"
#include "KickShapedDucker.h"
#include "SubMonoProcessor.h"
#include "PeakMonitorAndGuard.h"
#include "TripleBuffer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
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
    filter.replaceKernel(1, replacement);
    double historyError = 0;
    for (int i = 0; i < frames; ++i)
    {
        if (i < switchAt)
            filter.feedSampleOnly(0, input.left[i]);
        else
        {
            float first = 0;
            const float reserve = filter.processSample(0, input.left[i], i < switchAt + 48 ? &first : nullptr, 1);
            historyError = std::max(historyError, std::abs(double(reserve) - input.left[i - 529]));
            if (i < switchAt + 48)
                historyError = std::max(historyError, std::abs(double(first) - expected.left[i]));
        }
    }
    check(historyError < 1e-5, "Convolver wakes both slots mid-partition and then renders reserve alone");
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
            phase = std::max(phase, phaseError(b / a, -90));
        };
        sweep(order, rate, 20, rate / 2 - 20, [&](int bin, double) { measure(iFft[bin], qFft[bin]); });
        for (double hz : {20., rate / 2 - 20})
            measure(response(i, hz, rate), response(q, hz, rate));

        check(filter.getLatencySamples() == 0 && i[0] == 0 && q[0] < 0, "IIR zero buffering and direct Q");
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

    fade.prepare(fs, 1, PhaseAlignmentEngine::liveFadeMs);
    render(0, start, output);
    fade.setPhase(pi);
    render(start, frames, output);
    const double liveHf = highBandDbfs(output);
    check(liveHf < -52, "LIVE shortened fade energy above 500 Hz");
    std::cout << "LIVE 9ms flip high_band_dBFS=" << liveHf << '\n';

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
using Engine = PhaseAlignmentEngine;

void testPhaseConventionAndBasis()
{
    constexpr int frames = 32768;
    constexpr double ref = 60;
    std::vector<float> source(frames), i(frames), q(frames), y(frames), exact(frames);
    std::vector<double> dsource(frames), di(frames), dq(frames), dy(frames);
    source[0] = dsource[0] = 1;
    const float* x[] {source.data()};
    float* ip[] {i.data()};
    float* qp[] {q.data()};
    float* yp[] {y.data()};
    const double* dx[] {dsource.data()};
    double* dip[] {di.data()};
    double* dqp[] {dq.data()};
    double* dyp[] {dy.data()};
    LinearPhaseHilbertFIR fir;
    fir.prepare(fs, 1);
    fir.process(x, ip, qp, frames);
    const double firPhase = degrees(std::arg(-response(q, ref, fs) / response(i, ref, fs)));
    EllipticHilbertIIR iir;
    iir.prepare(fs, 1);
    iir.process(dx, dip, dqp, frames);
    const double iirPhase = degrees(std::arg(-response(dq, ref, fs) / response(di, ref, fs)));
    LiveSubTaperAllPass live;
    live.prepare(fs, 1, pi / 2);
    live.process(dx, dyp, frames);
    const double livePhase = degrees(std::arg(response(dy, ref, fs)));
    SubTaperAllPassFIR taper;
    taper.prepare(fs, 1, pi / 2);
    taper.process(x, yp, frames);
    const int delay = taper.getLatencySamples();
    const double taperPhase = degrees(std::arg(response(y, ref, fs) * std::polar(1.0, 2 * pi * ref * delay / fs)));
    for (const double phase : {firPhase, iirPhase, taperPhase, livePhase})
        check(std::abs(phase - 90) < 1, "M2 common positive phase convention");
    std::cout << "M2 phase_deg FIR/IIR/SubFIR/SubLive=" << firPhase << '/' << iirPhase << '/'
              << taperPhase << '/' << livePhase << '\n';

    constexpr int size = 65536;
    juce::dsp::FFT fft(16);
    std::vector<std::complex<float>> h(size), kernel(size);
    double worstDb = 0;
    double worstTime = 0;
    double sumTime = 0;
    int calls = 0;
    std::size_t allocationCount = 0;
    for (const double angle : {-180., -137., -90., -25., 0., 15., 48., 90., 135., 180.})
    {
        const auto before = std::chrono::steady_clock::now();
        {
            AllocationGuard guard(allocationCount);
            taper.setPhase(angle * pi / 180);
        }
        const double elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - before).count();
        worstTime = std::max(worstTime, elapsed);
        sumTime += elapsed;
        ++calls;
        taper.reset();
        taper.process(x, yp, frames);
        h[0] = h[size / 2] = 1;
        for (int bin = 1; bin < size / 2; ++bin)
        {
            const double hz = bin * fs / size;
            const double dc = std::min(1.0, hz / 15);
            const double w = std::clamp((hz - 120) / 180, 0.0, 1.0);
            const double theta = angle * pi / 180 * 0.25 * (1 - std::cos(pi * dc)) * (1 + std::cos(pi * w));
            h[bin] = std::polar(1.0f, static_cast<float>(theta));
            h[size - bin] = std::conj(h[bin]);
        }
        fft.perform(h.data(), kernel.data(), true);
        for (int k = -delay; k <= delay; ++k)
        {
            exact[k + delay] = static_cast<float>(kicklock::v2::detail::kaiser(k, delay))
                * kernel[(size + k) % size].real();
        }
        const auto a = spectrum(y, 16), b = spectrum(exact, 16);
        sweep(16, fs, 20, 20000, [&](int bin, double) {
            worstDb = std::max(worstDb, std::abs(db(std::abs(a[bin]) / std::abs(b[bin]))));
        });
        worstDb = std::max(worstDb, std::abs(db(std::abs(response(y, 20, fs) / response(exact, 20, fs)))));
    }
    check(worstDb < 0.01 && allocationCount == 0, "M2 Chebyshev accuracy and setter allocations");
    std::cout << "M2 Chebyshev delta_dB=" << worstDb << " mean_setPhase_us=" << sumTime / calls
              << " worst_setPhase_us=" << worstTime << " allocations=" << allocationCount << '\n';
}

double crest(std::span<const float> data)
{
    double peak = 0, energy = 0;
    for (const double x : data)
    {
        peak = std::max(peak, std::abs(x));
        energy += x * x;
    }
    return db(peak / std::sqrt(energy / data.size()));
}

struct OracleRoute
{
    Engine::LatencyMode latency;
    Engine::RotationMode rotation;
    const char* name;
};

constexpr int hitStart = 6144;
constexpr int hitLength = 3840;
constexpr int takeLength = 16384;
constexpr int grid = 24;
constexpr std::array materials {"52 Hz", "65.4 Hz", "808", "55 Hz saw"};

void makeHit(std::vector<float>& bass, std::vector<float>& kick, int material, int phase, bool edm,
             double glideSeconds = 0.035)
{
    double kickPhase = 0;
    double bassPhase = phase * pi / 12;
    for (int n = 0; n < takeLength; ++n)
    {
        const double t = std::max(0.0, (n - hitStart) / fs);
        const double kickHz = edm ? 52 + 148 * std::pow(std::max(0.0, 1 - t / 0.015), 3)
                                  : 50 + 150 * std::exp(-t / 0.004);
        kick[n] = n < hitStart ? 0.0f
            : static_cast<float>(0.65 * -std::expm1(-t / 0.001) * std::exp(-t / 0.09) * std::cos(kickPhase));
        if (n >= hitStart)
            kickPhase += 2 * pi * kickHz / fs;
        if (material == 3)
        {
            double saw = 0;
            for (int partial = 1; partial <= 30; ++partial)
                saw += std::sin(partial * bassPhase) / partial;
            bass[n] = static_cast<float>(0.4 * saw);
        }
        else
            bass[n] = static_cast<float>(0.5 * std::cos(bassPhase));

        const double bassHz = material == 0 ? 52 : material == 1 ? 65.4 : material == 2
                           ? 45 + 40 * std::exp(-t / glideSeconds) : 55;
        bassPhase += 2 * pi * bassHz / fs;
    }
    if (bass.size() >= 2 * takeLength)
    {
        std::copy_n(bass.begin(), takeLength, bass.begin() + takeLength);
        std::copy_n(kick.begin(), takeLength, kick.begin() + takeLength);
    }
}

struct OracleWindow
{
    int first, count, center = 0, width = 0;
    double weight(int sample) const
    {
        return width == 0 ? 1.0
            : 0.5 * (1 - std::cos(2 * pi * (first + sample - (center - width / 2)) / (width - 1)));
    }
};

OracleWindow analysisWindow(Engine::LatencyMode mode, int onset, double optimizeMs)
{
    const bool studio = mode == Engine::LatencyMode::Studio;
    const int width = studio ? 3072 : 1536;
    const int limit = studio ? 3840 : 1536;
    const int center = onset + static_cast<int>(std::lround(std::min(optimizeMs, studio ? 80.0 : 32.0) * fs / 1000));
    const int first = std::max(onset, center - width / 2);
    const int end = std::min(onset + limit, center + width / 2);
    return {first, end - first, center, width};
}

struct OracleEnergy
{
    static constexpr int maxBasis = 11;
    std::array<double, maxBasis> kickCross {};
    std::array<std::array<double, maxBasis>, maxBasis> bassGram {};
    double kick = 0, actualBass = 0, actualSum = 0;
    int dimensions = 0;

    struct Optimum { double sum = 0, bass = 0; };

    Optimum oracle(bool light, bool taper) const
    {
        Optimum best;
        for (int deg = -180; deg < 180; deg += light ? 180 : 1)
        {
            std::array<double, maxBasis> weights {};
            const double radians = deg * pi / 180;
            if (taper)
            {
                const double u = radians / pi;
                // Interpolate the filter outputs at Chebyshev nodes.
                for (int j = 0; j < dimensions; ++j)
                {
                    const auto phi = pi * (j + 0.5) / dimensions;
                    double t0 = 1, t1 = u;
                    double sum = 1;
                    for (int k = 1; k < dimensions; ++k)
                    {
                        sum += 2 * t1 * std::cos(k * phi);
                        const double next = 2 * u * t1 - t0;
                        t0 = t1;
                        t1 = next;
                    }
                    weights[j] = sum / dimensions;
                }
            }
            else
            {
                weights[0] = std::cos(radians);
                weights[1] = -std::sin(radians);
            }

            double cross = 0, bass = 0;
            for (int i = 0; i < dimensions; ++i)
            {
                cross += 2 * weights[i] * kickCross[i];
                for (int j = 0; j <= i; ++j)
                    bass += weights[i] * weights[j] * bassGram[i][j] * (i == j ? 1 : 2);
            }
            if (const double total = kick + cross + bass; total > best.sum)
                best = {total, bass};
        }
        return best;
    }
};

struct OracleMetrics
{
    double worst = 100, best = -100, largestGap = -100;
    double oracleWorst = 100, oracleBest = -100;

    double spread() const { return best - worst; }

    void add(const OracleEnergy& energy, bool light, bool taper)
    {
        const double gain = 10 * std::log10(energy.actualSum / (energy.kick + energy.actualBass));
        worst = std::min(worst, gain);
        best = std::max(best, gain);
        const auto optimum = energy.oracle(light, taper);
        const double oracleGain = 10 * std::log10(optimum.sum / (energy.kick + optimum.bass));
        oracleWorst = std::min(oracleWorst, oracleGain);
        oracleBest = std::max(oracleBest, oracleGain);
        largestGap = std::max(largestGap, 10 * std::log10(optimum.sum / energy.actualSum));
    }
};

class OracleFixture
{
public:
    explicit OracleFixture(OracleRoute requested)
        : route(requested), live(route.latency == Engine::LatencyMode::Live),
          taper(route.rotation == Engine::RotationMode::SubTaper),
          light(route.rotation == Engine::RotationMode::Light),
          frames(live ? 2 * takeLength : takeLength),
          bass(frames), kick(frames), rendered(frames), aligned(frames)
    {
        engine.prepare(fs, 1, route.latency);
        if (taper)
            taperFilter.prepare(fs, 1);
        else if (live)
            iir.prepare(fs, 1);
        else
            fir.prepare(fs, 1);
        for (auto& signal : basis)
            signal.resize(frames);
    }

    void render(int material, int phase, double optimizeMs, bool edm = false, double glideSeconds = 0.035)
    {
        makeHit(bass, kick, material, phase, edm, glideSeconds);
        Engine::Settings settings;
        settings.rotation = route.rotation;
        settings.optimizeAtMs = optimizeMs;
        engine.setSettings(settings);
        engine.reset();
        const float* in[] {bass.data()};
        float* out[] {rendered.data()};
        if (live)
        {
            // Keep first-hit telemetry for causal checks and then render an
            // identical hit without resetting the engine or its learned phase.
            engine.process(in, kick.data(), nullptr, out, aligned.data(), takeLength);
            firstHit = engine.getTelemetry();
            const float* nextIn[] {bass.data() + takeLength};
            float* nextOut[] {rendered.data() + takeLength};
            engine.process(nextIn, kick.data() + takeLength, nullptr, nextOut,
                           aligned.data() + takeLength, takeLength);
        }
        else
        {
            engine.process(in, kick.data(), nullptr, out, aligned.data(), frames);
            firstHit = engine.getTelemetry();
        }
        check(engine.getTelemetry().validHits == (live ? 2 : 1), "Oracle fixture gets a valid estimate for each hit");

        if (taper)
        {
            for (int j = 0; j < OracleEnergy::maxBasis; ++j)
            {
                taperFilter.setPhase(pi * std::cos(pi * (j + 0.5) / OracleEnergy::maxBasis));
                taperFilter.reset();
                float* basisOut[] {basis[j].data()};
                taperFilter.process(in, basisOut, frames);
            }
        }
        else if (live)
        {
            iir.reset();
            std::vector<double> x(bass.begin(), bass.end()), i(frames), q(frames);
            const double* input[] {x.data()};
            double* outputI[] {i.data()};
            double* outputQ[] {q.data()};
            iir.process(input, outputI, outputQ, frames);
            std::copy(i.begin(), i.end(), basis[0].begin());
            std::copy(q.begin(), q.end(), basis[1].begin());
        }
        else
        {
            fir.reset();
            float* outputI[] {basis[0].data()};
            float* outputQ[] {basis[1].data()};
            fir.process(in, outputI, outputQ, frames);
        }
    }

    OracleEnergy causalOracleEnergy(double optimize = 16.0) const
    {
        // Independent sample-indexed accumulation, using the exact unrotated
        // IIR branches and three identically configured low-pass filters.
        using LowPass = kicklock::v2::AnalyticPhaseEstimator::LowPass;
        LowPass kickFilter, iFilter, qFilter;
        for (auto* filter : {&kickFilter, &iFilter, &qFilter})
            filter->prepare(fs);
        OracleEnergy energy;
        energy.dimensions = 2;
        const auto first = firstHit.lastOnset + static_cast<int>(std::lround(fs * Engine::liveBodyStartMs / 1000.0));
        const auto end = firstHit.lastOnset + static_cast<int>(std::lround(fs * std::clamp(optimize, 14.0, 30.0) / 1000.0));
        const double rampSamples = static_cast<double>(std::lround(fs * Engine::liveBodyRampMs / 1000.0));
        check(firstHit.lastDecision == end - 1, "LIVE decision ends at clamped Optimize At");
        const double cosine = std::cos(firstHit.lastAcceptedAngle);
        const double sine = std::sin(firstHit.lastAcceptedAngle);
        for (int n = 0; n < end; ++n)
        {
            const double k = kickFilter.process(kick[n]);
            const double i = iFilter.process(basis[0][n]);
            const double q = qFilter.process(basis[1][n]);
            if (n < first)
                continue;
            const double w = 0.5 * (1 - std::cos(pi * std::min(1.0, (n - first) / rampSamples)));
            const double bass = cosine * i - sine * q;
            energy.kick += w * k * k;
            energy.kickCross[0] += w * k * i;
            energy.kickCross[1] += w * k * q;
            energy.bassGram[0][0] += w * i * i;
            energy.bassGram[1][0] += w * i * q;
            energy.bassGram[1][1] += w * q * q;
            energy.actualBass += w * bass * bass;
            energy.actualSum += w * (k + bass) * (k + bass);
        }
        return energy;
    }

    OracleEnergy measure(OracleWindow window) const
    {
        const int pdc = engine.getLatencySamples();
        const int basisDelay = taper ? taperFilter.getLatencySamples() : live ? 0 : fir.getLatencySamples();
        OracleEnergy energy;
        energy.dimensions = taper ? OracleEnergy::maxBasis : 2;
        for (int n = 0; n < window.count; ++n)
        {
            const int sample = window.first + n;
            const double w = window.weight(n);
            const double k = aligned[sample + pdc], b = rendered[sample + pdc];
            energy.kick += w * k * k;
            energy.actualBass += w * b * b;
            energy.actualSum += w * (k + b) * (k + b);
            for (int i = 0; i < energy.dimensions; ++i)
            {
                const double x = basis[i][sample + basisDelay];
                energy.kickCross[i] += w * k * x;
                for (int j = 0; j <= i; ++j)
                    energy.bassGram[i][j] += w * x * basis[j][sample + basisDelay];
            }
        }
        return energy;
    }

    OracleRoute route;
    bool live, taper, light;
    int frames;
    Engine engine;
    LinearPhaseHilbertFIR fir;
    EllipticHilbertIIR iir;
    SubTaperAllPassFIR taperFilter;
    std::vector<float> bass, kick, rendered, aligned;
    std::array<std::vector<float>, OracleEnergy::maxBasis> basis;
    Engine::Telemetry firstHit;
};

void printOracle(const char* label, const char* material, const OracleMetrics& result)
{
    std::cout << label << " bass=" << material << " worst_dB=" << result.worst
              << " gap_dB=" << result.largestGap << " spread_dB=" << result.spread() << '\n';
}

void testEngineSweep()
{
    const std::array routes {
        OracleRoute{Engine::LatencyMode::Studio, Engine::RotationMode::Full, "Studio/Full"},
        OracleRoute{Engine::LatencyMode::Studio, Engine::RotationMode::SubTaper, "Studio/SubTaper"},
        OracleRoute{Engine::LatencyMode::Studio, Engine::RotationMode::Light, "Studio/Light"},
        OracleRoute{Engine::LatencyMode::Short, Engine::RotationMode::Full, "Short/Full"},
        OracleRoute{Engine::LatencyMode::Live, Engine::RotationMode::Full, "Live/Full"}
    };
    for (const auto route : routes)
    {
        OracleFixture fixture(route);
        const bool studio = route.latency == Engine::LatencyMode::Studio;
        const double optimize = studio ? 36 : 16;
        double latestFinish = 0;
        for (int material = 0; material < static_cast<int>(materials.size()); ++material)
        {
            OracleMetrics result, repeated, causal;
            double crestError = 0;
            for (int phase = 0; phase < grid; ++phase)
            {
                fixture.render(material, phase, optimize);
                const auto onset = static_cast<int>(fixture.firstHit.lastOnset);
                const auto decision = static_cast<int>(fixture.firstHit.lastDecision);
                const auto window = fixture.live ? OracleWindow{hitStart + 1632, 2208}
                                                : analysisWindow(route.latency, onset, optimize);
                result.add(fixture.measure(window), fixture.light, fixture.taper);
                if (fixture.live)
                {
                    repeated.add(fixture.measure({takeLength + hitStart, hitLength}), false, false);
                    causal.add(fixture.causalOracleEnergy(optimize), false, false);
                    check(decision + 384 <= window.first, "LIVE target starts after fade");
                    latestFinish = std::max(latestFinish, (decision + 384 - hitStart) * 1000 / fs);
                    check(fixture.aligned[hitStart + 71] == fixture.kick[hitStart + 71],
                          "LIVE kick remains sample-aligned");
                }
                if (fixture.light && material == 3)
                {
                    const auto original = std::span<const float>(fixture.bass).subspan(window.first, window.count);
                    const auto output = std::span<const float>(fixture.rendered).subspan(
                        window.first + fixture.engine.getLatencySamples(), window.count);
                    crestError = std::max(crestError, std::abs(crest(output) - crest(original)));
                }
                if (studio)
                    check(decision == window.first + window.count - 1 && hitStart + 4608 - decision >= 768,
                          "Studio decision ends clipped window with at least 16 ms before attack");
                if (!studio && !fixture.live)
                    check(decision == window.first + window.count - 1, "Short decision ends clipped window");
            }
            printOracle(route.name, materials[material], result);
            if (fixture.light)
            {
                check(result.largestGap <= 0.15 && result.worst >= 0, "Studio Light oracle and nonnegative gain");
                if (material == 3)
                {
                    check(crestError <= 0.01, "Studio Light preserves saw crest");
                    std::cout << "Light saw crest_error_dB=" << crestError << '\n';
                }
            }
            else if (studio)
                check(result.largestGap <= 0.05 && result.spread() <= 0.10, "Studio oracle and phase spread");
            else if (!fixture.live)
            {
                const double oracleSpread = result.oracleBest - result.oracleWorst;
                const double spreadLimit = material == 3 ? oracleSpread + 0.05 : 0.15;
                check(result.largestGap <= 0.15 && result.spread() <= spreadLimit,
                      "Short oracle and material-specific phase spread");
                if (material == 3)
                    std::cout << "Short saw oracle_spread_dB=" << oracleSpread
                              << " engine_spread_dB=" << result.spread() << '\n';
            }
            else
            {
                printOracle("Live/Full repeat 0..80ms", materials[material], repeated);
                printOracle("Live/Full causal 3.5..16ms", materials[material], causal);
                check(causal.largestGap <= 0.15, "LIVE matches the sample-aligned causal energy oracle");
                if (material == 0)
                    check(result.largestGap <= 0.25 && result.spread() <= 0.25 && result.worst > 1.5,
                          "LIVE 52 Hz post-transition oracle, spread and gain");
                if (material == 3)
                    check(result.worst > 1, "LIVE saw exceeds incoherent sum by 1 dB after fade");
            }
        }
        if (fixture.live)
        {
            check(latestFinish >= 23 && latestFinish <= 25, "LIVE optimize=16 switches fully between 23 and 25 ms");
            std::cout << "LIVE latest_fade_end_ms=" << latestFinish << '\n';
        }
    }
}

void testOptimizeAndEdm()
{
    OracleFixture full({Engine::LatencyMode::Studio, Engine::RotationMode::Full, "Studio/Full"});
    std::array<std::array<double, 2>, 2> crossEnergy {};
    for (const double optimize : {0., 20., 55., 80.})
    {
        OracleMetrics metrics;
        int first = 0, end = 0;
        for (int phase = 0; phase < grid; ++phase)
        {
            full.render(1, phase, optimize);
            const int onset = static_cast<int>(full.firstHit.lastOnset);
            const auto window = analysisWindow(full.route.latency, onset, optimize);
            check(full.firstHit.lastDecision == window.first + window.count - 1,
                  "Optimize At clips both ends without shifting the Hann center");
            metrics.add(full.measure(window), false, false);
            if (optimize == 20 || optimize == 55)
            {
                const int setting = optimize == 20 ? 0 : 1;
                crossEnergy[setting][0] += full.measure(analysisWindow(full.route.latency, onset, 20)).actualSum;
                crossEnergy[setting][1] += full.measure(analysisWindow(full.route.latency, onset, 55)).actualSum;
            }
            first = window.first - onset;
            end = first + window.count;
        }
        if (optimize == 20 || optimize == 55)
            check(metrics.largestGap <= 0.05, "Optimize At matches its local oracle");
        std::cout << "Optimize At=" << optimize << " window_ms=" << first * 1000 / fs << ".." << end * 1000 / fs
                  << " worst_dB=" << metrics.worst << " gap_dB=" << metrics.largestGap << '\n';
    }

    const double earlyAdvantage = 10 * std::log10(crossEnergy[0][0] / crossEnergy[1][0]);
    const double lateAdvantage = 10 * std::log10(crossEnergy[1][1] / crossEnergy[0][1]);
    check(earlyAdvantage > 0 && lateAdvantage > 0, "Optimize At favors the selected local window");
    std::cout << "Optimize At cross-window advantage_dB early=" << earlyAdvantage
              << " late=" << lateAdvantage << '\n';

    OracleFixture shortRoute({Engine::LatencyMode::Short, Engine::RotationMode::Full, "Short/Full"});
    for (const double optimize : {0., 16., 32., 80.})
    {
        shortRoute.render(0, 5, optimize);
        const auto onset = static_cast<int>(shortRoute.firstHit.lastOnset);
        const auto window = analysisWindow(shortRoute.route.latency, onset, optimize);
        check(shortRoute.firstHit.lastDecision == window.first + window.count - 1
              && window.first >= onset && window.first + window.count <= onset + 1536,
              "Short clipped Hann stays within 0..32 ms");
    }

    OracleFixture sub({Engine::LatencyMode::Studio, Engine::RotationMode::SubTaper, "Studio/SubTaper"});
    for (auto* fixture : {&full, &sub})
        for (const int material : {0, 2})
        {
            OracleMetrics metrics;
            for (int phase = 0; phase < grid; ++phase)
            {
                fixture->render(material, phase, 36, true);
                metrics.add(fixture->measure({hitStart, hitLength}), false, fixture->taper);
            }
            printOracle(fixture->taper ? "EDM Studio/SubTaper" : "EDM Studio/Full", materials[material], metrics);
            check(metrics.worst > 1.5, "EDM full hit is over 1.5 dB above the incoherent sum");
        }
    OracleFixture live({Engine::LatencyMode::Live, Engine::RotationMode::Full, "Live/Full"});
    for (const double optimize : {5., 14., 22., 30., 80.})
    {
        live.render(0, 5, optimize);
        const auto expectedEnd = static_cast<int>(std::lround(fs * std::clamp(optimize, 14.0, 30.0) / 1000.0));
        check(live.firstHit.lastDecision == live.firstHit.lastOnset + expectedEnd - 1,
              "LIVE Optimize At clamps honestly to 14..30 ms");
    }
    for (const int material : {0, 2})
    {
        OracleMetrics metrics;
        for (int phase = 0; phase < grid; ++phase)
        {
            // Test a fast EDM 808 glide separately from the 35-ms glide
            // retained in the slow-sweep diagnostics and Studio regression.
            live.render(material, phase, 36, true, 0.008);
            metrics.add(live.measure({hitStart + 1824, 2016}), false, false);
        }
        printOracle("EDM Live/Full 38..80ms", materials[material], metrics);
        check(metrics.worst > (material == 0 ? 1.5 : 0.5), "EDM LIVE exceeds constructive gain threshold after fade");
    }
}

void testEngineTimingAndRealtime()
{
    KickOnsetDetector detector;
    detector.prepare(fs);
    detector.setParameters(-24, 100);
    int triggers = 0;
    for (int i = 0; i < 6000; ++i)
    {
        const double sample = (i < 500 || (i >= 2400 && i < 2700) || i >= 5400)
            ? std::cos(2 * pi * 62 * i / fs) * 0.5 : 0;
        triggers += detector.processSample(sample, sample);
    }
    check(triggers == 2, "M2 onset hold suppresses double trigger");
    // Soft sinusoidal 808 kick with 6 ms attack ramp: all 4 hits detected, 0 double triggers.
    detector.reset();
    detector.setParameters(-24, 100);
    int softTriggers = 0;
    for (int i = 0; i < 48000; ++i)
    {
        const int local = i % 12000;
        const double t = local / fs;
        const double env = local < 288 ? (local / 288.0) : std::exp(-(t - 0.006) / 0.070);
        const double sample = 0.5 * env * std::sin(2 * pi * 50 * t);
        softTriggers += detector.processSample(sample, sample);
    }
    check(softTriggers == 4, "Soft 6 ms attack 808 kick triggers exactly once per hit");
    check(MusicalTime::milliseconds(MusicalTime::Unit::DottedEighth, 0, 120) == 375,
          "M2 musical units");

    Engine engine;
    engine.prepare(fs, 1, Engine::LatencyMode::Studio);
    Engine::Settings settings;
    settings.align = Engine::AlignMode::Static;
    engine.setSettings(settings);
    engine.triggerAutoAlignOnce();
    constexpr int frames = 60000;
    std::vector<float> bass(frames), kick(frames), out(frames);
    const auto render = [&](int offset, int count)
    {
        const float* input[] {bass.data() + offset};
        float* output[] {out.data() + offset};
        engine.process(input, kick.data() + offset, nullptr, output, nullptr, count);
    };
    constexpr double target = pi / 3;
    for (int i = 0; i < frames; ++i)
    {
        bass[i] = static_cast<float>(0.6 * std::cos(2 * pi * 60 * i / fs));
        if (i >= 6000 && i < 46000 && (i - 6000) % 12000 < 4600)
            kick[i] = static_cast<float>(0.6 * std::cos(2 * pi * 60 * i / fs + target));
    }
    render(0, frames);
    const auto staticInfo = engine.getTelemetry();
    check(staticInfo.autoAlign == Engine::AutoAlignStatus::Complete && staticInfo.autoAlignHits == 4
           && std::abs(degrees(staticInfo.foundRadians - target)) < 5, "M2 Static completes after four hits");
    std::cout << "M2 onset_triggers=" << triggers << " static_hits=" << staticInfo.autoAlignHits
              << " static_angle_deg=" << degrees(staticInfo.foundRadians) << '\n';

    engine.prepare(fs, 1, Engine::LatencyMode::Live);
    settings.align = Engine::AlignMode::Follow;
    engine.setSettings(settings);
    // Capture the IIR phase at the test frequency to specify the optimal
    // compensation relative to the processed I branch.
    EllipticHilbertIIR iir;
    iir.prepare(fs, 1);
    std::vector<double> impulse(32768), i(impulse.size()), q(impulse.size());
    impulse.front() = 1;
    const double* ip[] {impulse.data()};
    double* opI[] {i.data()};
    double* opQ[] {q.data()};
    iir.process(ip, opI, opQ, static_cast<int>(impulse.size()));
    const double iPhase = std::arg(response(i, 60, fs));
    for (int n = 0; n < frames; ++n)
        kick[n] = static_cast<float>(0.6 * std::cos(2 * pi * 60 * n / fs + iPhase + target));
    render(0, frames / 2);
    const auto decision = engine.getTelemetry().lastDecision;
    const double followed = engine.getTelemetry().angleRadians;
    for (int n = frames / 2; n < frames * 3 / 4; ++n)
        kick[n] = static_cast<float>(0.6 * std::cos(2 * pi * 60 * n / fs + iPhase + target + 5 * pi / 180));
    std::fill(kick.begin() + frames * 3 / 4, kick.end(), 1e-5f);
    render(frames / 2, frames / 2);
    check(std::abs(degrees(followed - target)) < 5, "M2 Follow converges at the IIR output");
    check(engine.getTelemetry().lastDecision == decision, "M2 Follow holds under 12 degrees and silence");
    std::cout << "M2 Follow angle_deg=" << degrees(followed) << " retained_deg="
              << degrees(engine.getTelemetry().angleRadians) << '\n';

    std::array<float, 1024> left {}, right {}, side {}, a {}, b {}, aligned {};
    const float* input[] {left.data(), right.data()};
    float* output[] {a.data(), b.data()};
    for (const auto rate : {44100., 48000., 96000., 192000.})
        for (auto latency : {Engine::LatencyMode::Studio, Engine::LatencyMode::Short, Engine::LatencyMode::Live})
        {
            engine.prepare(rate, 2, latency);
            settings.align = Engine::AlignMode::PerHit;
            settings.thresholdDb = -40;
            engine.setSettings(settings);
            const int expected = latency == Engine::LatencyMode::Live ? 0
                : latency == Engine::LatencyMode::Studio ? int(std::lround(rate * 0.096))
                : rate <= 48000 ? 2048 : rate <= 96000 ? 4096 : 8192;
            std::size_t allocations = 0;
            int nonFinite = 0, decisions = 0;
            double stereoDelta = 0;
            for (auto rotation : {Engine::RotationMode::Full, Engine::RotationMode::SubTaper, Engine::RotationMode::Light})
                for (auto align : {Engine::AlignMode::PerHit, Engine::AlignMode::Follow, Engine::AlignMode::Static})
                {
                    engine.reset();
                    settings.rotation = rotation;
                    settings.align = align;
                    settings.manualPhaseOffsetDeg = 30;
                    {
                        AllocationGuard guard(allocations);
                        engine.setSettings(settings);
                        engine.triggerAutoAlignOnce();
                    }
                    check(engine.getLatencySamples() == expected, "M2 PDC invariant");
                    int sample = 0;
                    for (int block : blocks)
                        for (int repeat = 0; repeat < 8; ++repeat)
                        {
                            for (int n = 0; n < block; ++n, ++sample)
                            {
                                left[n] = static_cast<float>(0.6 * std::cos(2 * pi * 60 * sample / rate));
                                right[n] = -left[n];
                                side[n] = sample > int(rate * 0.03) && sample < int(rate * 0.15) ? left[n] : 0;
                            }
                            // Identical magnitudes with inversion in a trial without
                            // signal on the summed bass analysis input.
                            {
                                AllocationGuard guard(allocations);
                                engine.process(input, side.data(), nullptr, output, aligned.data(), block);
                            }
                            for (int n = 0; n < block; ++n)
                            {
                                nonFinite += !std::isfinite(a[n]) + !std::isfinite(b[n]) + !std::isfinite(aligned[n]);
                                stereoDelta = std::max(stereoDelta, std::abs(double(a[n]) + b[n]));
                            }
                        }
                    // A coherent stereo trial forces actual event decisions and
                    // coefficient changes under the guard as well.
                    if (align == Engine::AlignMode::PerHit)
                    {
                        engine.reset();
                        sample = 0;
                        for (int block : blocks)
                            for (int repeat = 0; repeat < 16; ++repeat)
                            {
                                for (int n = 0; n < block; ++n, ++sample)
                                {
                                    const auto phase = 2 * pi * 60 * sample / rate;
                                    left[n] = static_cast<float>(0.6 * std::cos(phase));
                                    right[n] = static_cast<float>(0.6 * std::cos(phase + 0.3));
                                    side[n] = sample >= int(rate * 0.03) && sample < int(rate * 0.16)
                                        ? static_cast<float>(0.6 * std::cos(phase + 1.8)) : 0;
                                }
                                {
                                    AllocationGuard guard(allocations);
                                    engine.process(input, side.data(), nullptr, output, aligned.data(), block);
                                }
                                for (int n = 0; n < block; ++n)
                                    nonFinite += !std::isfinite(a[n]) + !std::isfinite(b[n]) + !std::isfinite(aligned[n]);
                            }
                        decisions += engine.getTelemetry().validHits;
                    }
                }
            check(allocations == 0 && nonFinite == 0 && stereoDelta < 1e-6 && decisions >= 3,
                  "M2 realtime, stereo polarity and guarded hit decisions");
            std::cout << "M2 engine fs=" << rate << " pdc=" << expected << " allocations=" << allocations
                      << " nonfinite=" << nonFinite << " stereo_null=" << stereoDelta
                      << " guarded_hit_decisions=" << decisions << '\n';
        }
}

void testSawHarmonicAndStereo()
{
    constexpr int frames = 26500;
    constexpr int crestStart = 11000;
    constexpr int crestSize = 9600;
    Engine engine;
    engine.prepare(fs, 2, Engine::LatencyMode::Studio);
    Engine::Settings configuration;
    const int pdc = engine.getLatencySamples();
    Stereo input(frames), audio(frames);
    std::vector<float> kick(frames);
    makeHit(input.left, kick, 3, 0, false);
    for (int n = takeLength; n < frames; ++n)
    {
        double saw = 0;
        for (int partial = 1; partial <= 30; ++partial)
            saw += std::sin(partial * 2 * pi * 55 * n / fs) / partial;
        input.left[n] = static_cast<float>(0.4 * saw);
    }
    input.right = input.left;
    const float* in[] {input.left.data(), input.right.data()};
    float* out[] {audio.left.data(), audio.right.data()};

    configuration.align = Engine::AlignMode::Static;
    configuration.manualPhaseOffsetDeg = 90;
    for (auto rotation : {Engine::RotationMode::SubTaper, Engine::RotationMode::Full})
    {
        configuration.rotation = rotation;
        engine.setSettings(configuration);
        engine.reset();
        engine.process(in, nullptr, nullptr, out, nullptr, frames);
        const double delta = crest(std::span<const float>(audio.left).subspan(crestStart + pdc, crestSize))
                           - crest(std::span<const float>(input.left).subspan(crestStart, crestSize));
        std::cout << "M2 saw crest shift_dB=" << delta << " route="
                  << (rotation == Engine::RotationMode::Full ? "Full" : "SubTaper") << '\n';
    }

    configuration.rotation = Engine::RotationMode::SubTaper;
    configuration.manualPhaseOffsetDeg = 180;
    engine.setSettings(configuration);
    engine.reset();
    for (int n = 0; n < frames; ++n)
    {
        const double sub = 2 * pi * 60 * n / fs;
        const double harmonic = 2 * pi * 840 * n / fs;
        input.left[n] = static_cast<float>(0.55 * std::cos(sub) + 0.2 * std::cos(harmonic));
        input.right[n] = static_cast<float>(0.55 * std::cos(sub + pi / 6) + 0.2 * std::cos(harmonic + pi / 6));
    }
    engine.process(in, nullptr, nullptr, out, nullptr, frames);
    const auto slice = [](const std::vector<float>& values, int start)
    {
        return std::vector<float>(values.begin() + start, values.begin() + start + 4800);
    };
    const auto left = slice(audio.left, pdc + 14400);
    const auto right = slice(audio.right, pdc + 14400);
    const auto original = slice(input.left, 14400);
    const double highError = phaseError(response(left, 840, fs) / response(original, 840, fs), 0);
    const double stereoError = phaseError(response(right, 60, fs) / response(left, 60, fs), 30);
    check(highError < 2, "M2 SubTaper preserves the 840-Hz harmonic phase");
    check(stereoError < 0.1, "M2 stereo preserves a nontrivial phase offset");
    std::cout << "M2 SubTaper 840Hz_phase_error_deg=" << highError
              << " stereo_30deg_error_deg=" << stereoError << '\n';
}


void testPostChain()
{
    using namespace kicklock::v2;
    KickShapedDucker ducker;
    ducker.prepare(fs, 1);
    float bass = 0.314159f;
    ducker.process(&bass, 1, 1.0f);
    check(bass == 0.314159f, "ducker Off is bit transparent");
    ducker.setParameters(KickShapedDucker::DuckMode::Full, 0.75, 140, 90);
    for (int n = 0; n < 1000; ++n)
    {
        bass = 1;
        ducker.process(&bass, 1, 1);
    }
    const double fullGain = bass;
    for (int n = 0; n <= 4320; ++n)
    {
        bass = 1;
        ducker.process(&bass, 1, 0);
    }
    check(fullGain < 0.26 && bass > 0.99, "ducker attacks and releases to within 1% in 90 ms");
    const double releasedGain = bass;

    const auto lowOnly = [&](double hz)
    {
        ducker.prepare(fs, 1);
        ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0.8, 140, 90);
        double energy = 0, reference = 0;
        for (int n = 0; n < 9600; ++n)
        {
            bass = static_cast<float>(std::sin(2 * pi * hz * n / fs));
            const double dry = bass;
            ducker.process(&bass, 1, 1);
            if (n >= 4800)
            {
                energy += bass * bass;
                reference += dry * dry;
            }
        }
        return 10 * std::log10(energy / reference);
    };
    const auto low = lowOnly(50);
    const auto high = lowOnly(1000);
    ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0, 140, 90);
    for (int n = 0; n < 240; ++n)
    {
        bass = 0.314159f;
        ducker.process(&bass, 1, 1);
    }
    check(bass == 0.314159f && ducker.getDuckGain() == 1, "settled zero depth is bit-transparent");
    const auto center = lowOnly(140);
    check(low < -10 && center < 0 && std::abs(high) < 0.15, "parallel shelves duck lows without crossover boost");
    for (const auto hz : {50., 80., 140., 350., 1000.})
    {
        ducker.prepare(fs, 1);
        ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0.01, 140, 90);
        bool exact = true;
        for (int n = 0; n < 12000; ++n)
        {
            const auto dry = static_cast<float>(0.3 * std::sin(2 * pi * hz * n / fs));
            bass = dry;
            ducker.process(&bass, 1, 0);
            exact &= bass == dry;
        }
        check(exact, "no kick + Low-Only 1% leaves bass exactly unchanged");
    }

    // Toggle modes and automate depth on sustained DC with a warm filter. A
    // one-sample jump > 0.01 would be an unintended switching transient.
    ducker.prepare(fs, 1);
    float previous = 1;
    double maxStep = 0;
    for (int n = 0; n < 4000; ++n)
    {
        if (n == 0) ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0.9, 140, 90);
        if (n == 800) ducker.setParameters(KickShapedDucker::DuckMode::Full, 0.9, 140, 90);
        if (n == 1600) ducker.setParameters(KickShapedDucker::DuckMode::Off, 0.9, 140, 90);
        if (n == 2400) ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0, 140, 90);
        if (n == 3200) ducker.setParameters(KickShapedDucker::DuckMode::LowOnly, 0.9, 140, 90);
        bass = 1;
        ducker.process(&bass, 1, 1);
        maxStep = std::max(maxStep, std::abs(double(bass) - previous));
        previous = bass;
    }
    check(maxStep < 0.01, "duck mode and depth automate without single-sample jumps");
    ducker.prepare(fs, 1);
    ducker.setParameters(KickShapedDucker::DuckMode::Full, 0.5, 140, 90);
    for (int n = 0; n < 1000; ++n)
    {
        bass = 1.0f;
        ducker.process(&bass, 1, 0.25118864f); // -12 dBFS kick
    }
    const double quietDb = db(bass);
    check(std::abs(quietDb - (-6.02)) < 0.35, "auto-normalized ducker achieves ~-6 dB at 50% on a -12 dBFS kick");
    std::cout << "Phase4 quiet_kick_ducker_50_dB=" << quietDb << '\n';

    SubMonoProcessor mono;
    double maxMidError = 0;
    const auto sideGain = [&](double hz)
    {
        mono.prepare(fs);
        mono.setParameters(true, 100);
        double sideEnergy = 0, reference = 0;
        for (int n = 0; n < 9600; ++n)
        {
            const auto side = static_cast<float>(0.5 * std::sin(2 * pi * hz * n / fs));
            float stereo[] {0.25f + side, 0.25f - side};
            const double originalMid = (double(stereo[0]) + stereo[1]) * 0.5;
            mono.process(stereo, 2);
            maxMidError = std::max(maxMidError, std::abs((double(stereo[0]) + stereo[1]) * 0.5 - originalMid));
            if (n >= 4800)
            {
                const double filtered = (double(stereo[0]) - stereo[1]) * 0.5;
                reference += side * side;
                sideEnergy += filtered * filtered;
            }
        }
        return 10 * std::log10(sideEnergy / reference);
    };
    const auto side50 = sideGain(50);
    const auto side500 = sideGain(500);
    check(side50 < -20 && std::abs(side500) < 0.01 && maxMidError < 1e-7,
          "SubMono attenuates low Side, preserves high Side and Mid");
    mono.prepare(fs);
    float stereo[] {0.12345f, -0.2468f};
    mono.process(stereo, 2);
    check(stereo[0] == 0.12345f && stereo[1] == -0.2468f, "SubMono Off is bit transparent");

    PeakMonitorAndGuard guard;
    guard.prepare(fs);
    const float dry = 0.7f;
    bass = dry;
    guard.process(&bass, &dry, 1, 0.7f, true);
    const double guarded = db(std::abs(bass + 0.7f));
    check(!guard.overZeroDb() && std::abs(guard.sumPeakDb() - guarded) < 1e-5 && guarded <= -0.3
          && std::abs(guard.peakDeltaDb() - (guarded - db(1.4))) < 1e-5 && bass >= 0 && bass <= dry,
          "PeakGuard attenuates only bass, limits the first sample and measures the limited sum");
    const float silent = 0;
    for (const auto kick : {1.0f, float(std::pow(10.0, -1.0 / 20.0)), 1.1f})
    {
        guard.beginWindow();
        bass = silent;
        guard.process(&bass, &silent, 1, kick, true);
        check(bass == 0 && std::abs(guard.sumPeakDb() - db(kick)) < 1e-5 && guard.overZeroDb() == (kick > 1),
              "PeakGuard never injects kick into silent bass, even with prior gain reduction");
    }
    bass = -0.12f;
    guard.process(&bass, &dry, 1, 1.0f, true);
    check(bass <= 0 && std::abs(bass + 1.f) <= 1.f, "PeakGuard cannot worsen an opposing sum above the kick");
    guard.prepare(fs);
    bass = 0.12f;
    guard.process(&bass, &dry, 1, 0.1f, true);
    check(bass == 0.12f, "PeakGuard leaves quiet sums untouched");

    ClicklessBypass bypass;
    bypass.prepare(fs);
    std::vector<float> click(48000);
    for (std::size_t n = 0; n < click.size(); ++n)
    {
        if (n == 23712)
            bypass.setBypassed(true);
        const float aligned = static_cast<float>(std::sin(2 * pi * 55 * n / fs));
        click[n] = ClicklessBypass::process(-aligned, aligned, bypass.nextMix());
        if (n >= 24192)
            check(click[n] == aligned, "bypass preserves aligned dry samples");
    }
    const auto clickLevel = highBandDbfs(click);
    check(clickLevel < -52, "bypass spectral click threshold");
    std::cout << "M3 ducker full_gain=" << fullGain << " released_gain=" << releasedGain
              << " low_only_50_dB=" << low << " low_only_1k_dB=" << high
              << " SubMono_50_dB=" << side50 << " SubMono_500_dB=" << side500
              << " Mid_error=" << maxMidError << " PeakGuard_dBFS=" << guarded
              << " bypass_HF_dBFS=" << clickLevel << '\n';
}

void testLinkedPeakGuardRelease()
{
    PeakMonitorAndGuard guard;
    guard.prepare(fs);
    constexpr double knee = 0.707945784384138;
    double previousGain = 1, largestKneeStep = 0, largestStereoError = 0;
    float previousSum = 0;
    int crossings = 0;
    for (int n = 0; n < 48000; ++n)
    {
        const float x = float(0.7 * std::sin(2 * pi * 55 * n / fs));
        const float dry[] {x, 0.5f * x};
        float bass[] {dry[0], dry[1]};
        guard.process(bass, dry, 2, x, true);
        const double gain = x != 0 ? double(bass[0]) / x : previousGain;
        const float preSum = std::abs(2 * x);
        if (previousSum > knee && preSum <= knee)
        {
            ++crossings;
            largestKneeStep = std::max(largestKneeStep, std::abs(gain - previousGain));
        }
        largestStereoError = std::max(largestStereoError, std::abs(double(bass[0]) * 0.5 - bass[1]));
        previousGain = gain;
        previousSum = preSum;
    }
    const float peak = guard.sumPeakDb();
    const float dry[] {0, 0};
    float silent[] {0, 0};
    guard.process(silent, dry, 2, 1.1f, true);
    check(crossings == 110 && largestKneeStep < 0.000522 && largestStereoError == 0
          && peak <= -0.3 && silent[0] == 0 && silent[1] == 0,
          "linked PeakGuard has a continuous 40 ms knee release, bounded sum and zero leakage");
    std::cout << "M4 PeakGuard knee_crossings=" << crossings << " max_gain_step=" << largestKneeStep
              << " stereo_link_error=" << largestStereoError << " peak_dBFS=" << peak
              << " silent=" << silent[0] << '/' << silent[1] << '\n';
}

void testTripleBuffer()
{
    using namespace kicklock::v2;
    TripleBuffer<ScopeFrame> triple;
    constexpr std::uint64_t count = 12000;
    std::thread writer([&]
    {
        ScopeFrame frame {};
        for (std::uint64_t seq = 1; seq <= count; ++seq)
        {
            frame.frameSeq = seq;
            frame.kick.fill(static_cast<float>(seq));
            frame.bassPre.fill(static_cast<float>(seq + 1));
            frame.bassPost.fill(static_cast<float>(seq + 2));
            frame.sum.fill(static_cast<float>(seq + 3));
            frame.duckGain.fill(static_cast<float>(seq + 4));
            triple.publish(frame);
        }
    });
    ScopeFrame frame {};
    std::uint64_t last = 0;
    int torn = 0, readCount = 0;
    while (last != count)
    {
        if (!triple.read(frame))
        {
            std::this_thread::yield();
            continue;
        }
        const float seq = static_cast<float>(frame.frameSeq);
        torn += frame.frameSeq <= last;
        for (std::size_t i = 0; i < frame.kick.size(); ++i)
            torn += frame.kick[i] != seq || frame.bassPre[i] != seq + 1 || frame.bassPost[i] != seq + 2
                 || frame.sum[i] != seq + 3 || frame.duckGain[i] != seq + 4;
        last = frame.frameSeq;
        ++readCount;
    }
    writer.join();
    check(torn == 0 && readCount > 0, "triple buffer delivers complete monotone snapshots");
    std::cout << "M3 TripleBuffer written=" << count << " read=" << readCount << " torn=" << torn << '\n';
}

void testProcessorIntegration()
{
    KickLockAudioProcessor processor;
    auto& state = processor.apvts;
    const auto set = [&](const char* id, float value)
    {
        auto* parameter = state.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    const auto get = [&](const char* id) { return state.getRawParameterValue(id)->load(); };

    auto xml = juce::parseXML(R"(<PARAMETERS stateVersion="2" compareActiveSlot="0" compareSlot0DelayMs="2.75"
        compareSlot1DelayMs="-1.5"><PARAM id="delay_ms" value="2.75"/>
        <PARAM id="polarity_invert" value="1"/><PARAM id="allpass_freq" value="87"/>
        <PARAM id="unknown_legacy_param" value="42"/></PARAMETERS>)");
    juce::MemoryBlock bytes;
    juce::AudioProcessor::copyXmlToBinary(*xml, bytes);
    processor.setStateInformation(bytes.getData(), int(bytes.getSize()));
    const bool migrated = get("v2_align_mode") == 0 && get("v2_duck_mode") == 0
        && get("v2_sub_mono_enable") == 0 && std::abs(get("delay_ms") - 2.75f) < 1e-5f
        && get("polarity_invert") == 1 && std::abs(get("allpass_freq") - 87) < 1e-4f
        && state.getParameter("unknown_legacy_param") == nullptr;
    check(migrated, "v2 XML restores active controls and ignores unknown legacy PARAM entries");
    check(formatSignedDelayMs(0.0f) == "0.00 ms" && formatSignedDelayMs(-0.0001f) == "0.00 ms"
          && formatSignedDelayMs(4.32f) == "+4.32 ms" && formatSignedDelayMs(-4.32f) == "-4.32 ms",
          "formatSignedDelayMs formats signs and zero snap");
    {
        using Layout = juce::AudioProcessor::BusesLayout;
        const auto supports = [&](juce::AudioChannelSet in, juce::AudioChannelSet out, juce::AudioChannelSet sc) {
            Layout l;
            l.inputBuses.add(in);
            l.inputBuses.add(sc);
            l.outputBuses.add(out);
            return processor.isBusesLayoutSupported(l);
        };
        const auto mono = juce::AudioChannelSet::mono();
        const auto stereo = juce::AudioChannelSet::stereo();
        const auto off = juce::AudioChannelSet::disabled();
        check(supports(mono, mono, off) && supports(mono, mono, mono) && supports(stereo, stereo, off)
              && supports(stereo, stereo, stereo) && !supports(mono, stereo, off)
              && !supports(stereo, mono, off) && !supports(stereo, stereo, juce::AudioChannelSet::quadraphonic()),
              "bus layout support enforces symmetric main buses and mono/stereo/disabled sidechain");
    }

    set("v2_manual_phase_deg", 50);
    processor.selectCompareSlot(1);
    set("v2_manual_phase_deg", -25);
    processor.selectCompareSlot(0);
    check(std::abs(get("v2_manual_phase_deg") - (50)) < 0.0001f, "A/B restores v2 automation");
    processor.setUiScale(1.3f);
    processor.setLightTheme(true);
    processor.setShowSum(true);
    processor.getStateInformation(bytes);
    auto version2 = juce::AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    check(version2 != nullptr && version2->getIntAttribute("stateVersion") == 2, "v2 XML version");
    set("v2_manual_phase_deg", 0);
    processor.setStateInformation(bytes.getData(), int(bytes.getSize()));
    check(std::abs(get("v2_manual_phase_deg") - (50)) < 0.0001f && processor.getLightTheme() && processor.getShowSum()
        && std::abs(processor.getUiScale() - 1.3f) < 1e-6f, "v2 state round trip");
    processor.selectCompareSlot(1);
    check(std::abs(get("v2_manual_phase_deg") - (-25)) < 0.0001f, "v2 A/B XML round trip");

    processor.getUndoManager().clearUndoHistory();
    const float previous = get("v2_manual_phase_deg");
    processor.getUndoManager().beginNewTransaction("test phase");
    set("v2_manual_phase_deg", 15);
    check(processor.undo() && std::abs(get("v2_manual_phase_deg") - (previous)) < 0.0001f, "APVTS Undo");
    check(processor.redo() && std::abs(get("v2_manual_phase_deg") - (15)) < 0.0001f, "APVTS Redo");

    const std::array names {"EDM Tight", "Psytrance Rolling", "Trap 808 Glide", "Techno Rumble",
                            "Live Zero-Latency", "Neutral"};
    check(processor.getNumPrograms() == 6, "six factory programs");
    for (int i = 0; i != 6; ++i)
    {
        processor.setCurrentProgram(i);
        check(processor.getCurrentProgram() == i && processor.getProgramName(i) == names[i], "factory preset selection");
        if (i == 2)
            check(get("v2_align_mode") == 0, "Trap preset is Per-Hit");
        if (i == 4)
            check(get("v2_latency_mode") == 2, "Live preset has zero PDC");
    }
    check(processor.getBypassParameter() == state.getParameter("v2_bypass"), "host bypass parameter");

    set("v2_latency_mode", 0);
    processor.setRateAndBufferSizeDetails(fs, 1024);
    processor.prepareToPlay(fs, 1024);
    std::size_t allocations = 0;
    int nonFinite = 0;
    std::array<int, 3> pdc {};
    juce::MidiBuffer midi;
    for (int mode = 0; mode < 3; ++mode)
    {
        set("v2_latency_mode", static_cast<float>(mode));
        processor.prepareToPlay(fs, 1024); // This harness has no transport information.
        set("v2_duck_mode", 2);
        set("v2_duck_amount", 30);
        set("v2_sub_mono_enable", 1);
        set("v2_peak_guard", 1);
        int sample = 0;
        for (int size : blocks)
        {
            juce::AudioBuffer<float> block(4, size);
            for (int repeat = 0; repeat < 12; ++repeat)
            {
                for (int i = 0; i < size; ++i, ++sample)
                {
                    const float x = static_cast<float>(0.4 * std::sin(2 * pi * 60 * sample / fs));
                    block.setSample(0, i, x);
                    block.setSample(1, i, -x * 0.6f);
                    const float kick = (sample % 6000 < 800) ? x : 0;
                    block.setSample(2, i, kick);
                    block.setSample(3, i, kick);
                }
                {
                    AllocationGuard guard(allocations);
                    processor.processBlock(block, midi);
                }
                for (int i = 0; i < size; ++i)
                    nonFinite += !std::isfinite(block.getSample(0, i)) + !std::isfinite(block.getSample(1, i));
            }
        }
        processor.syncV2HostLatency();
        pdc[mode] = processor.getLatencySamples();
    }
    check(pdc == std::array{4608, 2048, 0}, "processor reports exact Studio/Short/Live PDC");
    check(allocations == 0 && nonFinite == 0, "processor callback allocates nothing and remains finite");
    kicklock::v2::ScopeFrame scope {};
    check(processor.readScopeFrame(scope) && scope.frameSeq != 0, "processor publishes real scope frames");
    check(std::any_of(scope.clashMap.begin(), scope.clashMap.end(), [](const auto& hit) { return hit.seq > 0; }),
          "scope snapshots include hit history");
    std::cout << "M3 Processor pdc=" << pdc[0] << '/' << pdc[1] << '/' << pdc[2]
              << " allocations=" << allocations << " nonfinite=" << nonFinite
              << " legacyMigration=" << migrated << " scopeSeq=" << scope.frameSeq << '\n';
    processor.applyFactoryPreset(5);
    for (int mode = 0; mode < 3; ++mode)
    {
        set("v2_latency_mode", static_cast<float>(mode));
        set("v2_bypass", 1);
        processor.prepareToPlay(fs, 1024);
        juce::AudioBuffer<float> impulse(4, 1024);
        int found = -1;
        for (int offset = 0; offset < 6144; offset += impulse.getNumSamples())
        {
            impulse.clear();
            if (offset == 0)
                impulse.setSample(0, 0, 0.5f);
            processor.processBlockBypassed(impulse, midi);
            for (int n = 0; n < impulse.getNumSamples(); ++n)
                if (impulse.getSample(0, n) != 0)
                {
                    check(found < 0 && impulse.getSample(0, n) == 0.5f, "host bypass impulse is bit-transparent");
                    found = offset + n;
                }
        }
        check(found == pdc[mode], "host bypass audio matches the exact PDC in every latency mode");
    }
    processor.releaseResources();
}

void setParameter(KickLockAudioProcessor& processor, const char* id, float value)
{
    auto* param = processor.apvts.getParameter(id);
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

void testStoppedPdcAndAutoDuckCompatibility()
{
    class PlayHead final : public juce::AudioPlayHead
    {
    public:
        juce::Optional<PositionInfo> getPosition() const override { return position; }
        PositionInfo position;
    } host;

    KickLockAudioProcessor processor;
    const auto duck = processor.apvts.getParameter("v2_duck_mode");
    const auto automatic = processor.apvts.getRawParameterValue("v2_duck_auto");
    check(duck->convertTo0to1(1.0f) == 0.5f && duck->convertTo0to1(2.0f) == 1.0f,
          "old normalized Off/Full/Low automation is unchanged");
    check(automatic->load() == 1.0f, "new projects default to Auto Duck");

    juce::ValueTree legacy("PARAMETERS");
    juce::ValueTree mode("PARAM");
    mode.setProperty("id", "v2_duck_mode", nullptr);
    mode.setProperty("value", 0.0f, nullptr);
    legacy.appendChild(mode, nullptr);
    juce::MemoryBlock data;
    juce::AudioProcessor::copyXmlToBinary(*legacy.createXml(), data);
    processor.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    check(automatic->load() == 0.0f, "legacy projects keep Auto Duck disabled");
    setParameter(processor, "v2_duck_auto", 1);
    processor.getStateInformation(data);
    setParameter(processor, "v2_duck_auto", 0);
    processor.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    check(automatic->load() == 1.0f, "Auto Duck survives state round trip");

    processor.setPlayHead(&host);
    processor.setRateAndBufferSizeDetails(48000, 128);
    processor.prepareToPlay(48000, 128);
    juce::AudioBuffer<float> block(4, 128);
    juce::MidiBuffer midi;
    const auto tick = [&] {
        block.clear();
        processor.processBlock(block, midi);
        processor.syncV2HostLatency(); // message-thread timer step, outside callback
    };
    host.position.setIsPlaying(true);
    tick();
    setParameter(processor, "v2_latency_mode", 2);
    tick();
    check(processor.getLatencySamples() == 4608 && processor.getV2LatencySamples() == 4608
              && processor.isLatencyChangePending(), "latency automation held while playing");
    host.position.setIsPlaying(false);
    tick();
    check(processor.getLatencySamples() == 4608 && !processor.isTransportStateKnown(),
          "a stopped flag without a host timeline is not a confirmed stop");
    host.position.setTimeInSeconds(std::numeric_limits<double>::quiet_NaN());
    tick();
    check(processor.getLatencySamples() == 4608 && !processor.isTransportStateKnown(),
          "null native VST3 context appears as non-finite seconds, not a confirmed stop");
    host.position.setTimeInSeconds(0.0);
    tick();
    check(processor.getLatencySamples() == 0 && processor.getV2LatencySamples() == 4608,
          "host informed while stopped before DSP uses the new delay");
    tick();
    check(processor.getLatencySamples() == 0 && processor.getV2LatencySamples() == 0
              && !processor.isLatencyChangePending(), "DSP consumes announced PDC on next block");
    processor.setPlayHead(nullptr);
    setParameter(processor, "v2_latency_mode", 0);
    tick();
    check(processor.getLatencySamples() == 0 && processor.isLatencyChangePending(),
          "unknown transport never hot switches latency");
    processor.prepareToPlay(48000, 128);
    check(processor.getLatencySamples() == 4608 && !processor.isLatencyChangePending(),
          "prepare applies the queued selection even without a playhead");
    processor.releaseResources();
}

void testChoiceAndManualCrossover()
{
    using kicklock::v2::detail::choiceIndex;
    check(choiceIndex(0.49f, 2) == 0 && choiceIndex(0.5f, 2) == 1 && choiceIndex(1.8f, 2) == 2
          && choiceIndex(-50, 2) == 0 && choiceIndex(100, 2) == 2
          && choiceIndex(std::numeric_limits<float>::quiet_NaN(), 2) == 0,
          "choice index rounds and bounds malformed input");
    KickLockAudioProcessor processor;
    processor.applyFactoryPreset(5);
    setParameter(processor, "v2_latency_mode", 1);
    setParameter(processor, "crossover_enable", 1);
    constexpr int blockSize = 128, frames = 16384;
    processor.prepareToPlay(fs, blockSize);
    juce::AudioBuffer<float> block(4, blockSize);
    juce::MidiBuffer midi;
    std::vector<float> impulse(frames);
    for (int n = 0; n < frames; n += blockSize)
    {
        block.clear();
        if (n == 0)
            block.setSample(0, 0, 1);
        processor.processBlock(block, midi);
        std::copy_n(block.getReadPointer(0), blockSize, impulse.begin() + n);
    }
    double maxErrorDb = 0;
    for (int i = 0; i <= 300; ++i)
    {
        const double hz = 20 * std::pow(1000.0, i / 300.0);
        maxErrorDb = std::max(maxErrorDb, std::abs(db(std::abs(response(impulse, hz, fs)))));
    }
    check(maxErrorDb <= 0.05, "Manual LR4 low + high is all-pass from 20 Hz to 20 kHz");
    std::cout << "M3.5 LR4 max_magnitude_error_dB=" << maxErrorDb << '\n';
}

void testLiveNeutralUsesOnePath()
{
    for (const int rotation : {0, 1, 2})
    {
        KickLockAudioProcessor processor;
        processor.applyFactoryPreset(5);
        setParameter(processor, "v2_rotation_mode", rotation);
        constexpr int blockSize = 128;
        processor.prepareToPlay(fs, blockSize);
        juce::AudioBuffer<float> block(4, blockSize);
        juce::MidiBuffer midi;
        std::array<float, blockSize> sample {};
        bool exact = true;
        for (int offset = 0; offset < 8192; offset += blockSize)
        {
            block.clear();
            for (int i = 0; i < blockSize; ++i)
                sample[i] = block.getWritePointer(0)[i] = float(0.4 * std::sin(2 * pi * 80 * (offset + i) / fs)
                    + 0.1 * std::sin(2 * pi * 3000 * (offset + i) / fs));
            processor.processBlock(block, midi);
            for (int i = 0; i < blockSize; ++i)
                exact &= block.getSample(0, i) == sample[i];
        }
        check(exact && processor.getLatencySamples() == 0, "neutral Live is exactly dry at zero PDC in every rotation mode");
    }
}

void testDuckerRateChange()
{
    using Ducker = kicklock::v2::KickShapedDucker;
    Ducker reused, fresh;
    reused.prepare(44100, 1);
    for (auto* d : {&reused, &fresh})
    {
        d->prepare(96000, 1);
        d->setParameters(Ducker::DuckMode::Full, 0.75, 140, 90);
    }
    bool identical = true;
    for (int n = 0; n < 12000; ++n)
    {
        float a = 1, b = 1;
        reused.process(&a, 1, n < 2000 ? 1.f : 0.f);
        fresh.process(&b, 1, n < 2000 ? 1.f : 0.f);
        identical &= a == b;
    }
    check(identical, "Duck release follows the new sample rate after prepare");
}

void testSilentBassAfterRelease()
{
    for (int rate : {44100, 48000, 96000})
    for (auto mode : {Engine::LatencyMode::Studio, Engine::LatencyMode::Short, Engine::LatencyMode::Live})
    {
        Engine engine;
        engine.prepare(rate, 1, mode);
        Engine::Settings settings;
        settings.thresholdDb = -24;
        settings.retriggerMs = 120;
        settings.bpm = 100;
        engine.setSettings(settings);
        const int period = rate * 3 / 5;
        std::vector<float> bass(period), kick(period), output(period), reference(period);
        for (int beat = 0; beat < 8; ++beat)
        {
            for (int i = 0; i < period; ++i)
            {
                const double t = double(i) / rate;
                const double wave = std::cos(2 * pi * 60 * t);
                bass[i] = beat == 4 ? 0.f : float(-0.35 * wave);
                kick[i] = t < 0.16 ? float(0.8 * wave * std::exp(-18 * t)) : 0.f;
            }
            const float* in[] { bass.data() };
            float* out[] { output.data() };
            engine.process(in, kick.data(), kick.data(), out, reference.data(), period);
            const auto& stats = engine.getTelemetry();
            check(stats.detectedHits == beat + 1 && stats.validHits == beat + (beat < 4 ? 1 : 0),
                  "A ringing analysis filter cannot substitute for a missing bass note");
        }
    }
}

void testWideAndRapidPerHitDecay()
{
    constexpr auto toSamples = [](double ms) { return static_cast<int>(fs * ms / 1000); };
    constexpr int length = toSamples(780), first = toSamples(120), second = toSamples(213),
        third = toSamples(316), burst = toSamples(46);
    using Latency = Engine::LatencyMode;
    for (const auto mode : {Latency::Studio, Latency::Short, Latency::Live})
    for (const auto rotation : {Engine::RotationMode::Full, Engine::RotationMode::Light})
    {
        Engine e;
        e.prepare(fs, 1, mode);
        Engine::Settings settings;
        settings.rotation = rotation;
        settings.retriggerMs = 50;
        e.setSettings(settings);
        const int pdc = e.getLatencySamples();
        std::vector<float> bass(length), left(length), right(length), out(length), mid(length), peak(length);
        for (int n = 0; n < length; ++n)
        {
            const auto t = n / fs;
            bass[n] = float(0.4 * std::cos(2 * pi * 50 * t));
            for (const auto onset : {first, second, third})
                if (n >= onset && n < onset + burst)
                {
                    const auto raw = -0.45 * std::cos(2 * pi * 50 * t) * std::exp(-(n - onset) / (fs * 0.023));
                    left[n] = static_cast<float>(raw);
                    right[n] = onset == first ? left[n] : onset == second ? -left[n] : 0;
                }
        }
        int markedWide = 0, nonFinite = 0;
        std::size_t hitsAllocated = 0;
        for (int n = 0; n < length; ++n)
        {
            const float* in[] { &bass[n] };
            float* output[] { &out[n] };
            {
                AllocationGuard guard(hitsAllocated);
                e.process(in, &left[n], &right[n], output, &mid[n], 1, &peak[n]);
            }
            if (n >= second && n < third && e.getTelemetry().wideKick && e.getTelemetry().alignmentRejected)
                ++markedWide;
            nonFinite += !std::isfinite(out[n]);
        }
        check(hitsAllocated == 0 && nonFinite == 0, "wide/rapid Per-Hit stays finite and allocation-free");
        check(e.getTelemetry().detectedHits == 3 && e.getTelemetry().validHits == 2 && markedWide > 0,
              "dual mono and hard-panned kick align; antiphase is detected but rejected");
        double delta = 0, residual = 0, peakMax = 0, gapResidual = 0;
        for (int n = 0; n < toSamples(45); ++n)
        {
            if (n >= toSamples(24))
                delta = std::max(delta, std::abs(double(out[first + pdc + n] - bass[first + n])));
            peakMax = std::max(peakMax, double(peak[second + pdc + n]));
            residual = std::max(residual, std::abs(double(mid[second + pdc + n])));
            if (n >= toSamples(40) || mode != Latency::Live)
                gapResidual = std::max(gapResidual, std::abs(double(out[second + pdc + n] - bass[second + n])));
        }
        check(delta > 0.05 && peakMax > 0.1 && residual == 0, "valid hit corrects, wide hit retains peak but no audible mid");
        check(gapResidual < (mode == Latency::Short ? 0.08 : 0.002),
              "rapid rejected hit does not inherit stale correction");
        bool dryTail = true;
        for (int n = toSamples(560); n < length - pdc; ++n)
            dryTail &= out[n + pdc] == bass[n];
        check(dryTail && !e.getTelemetry().alignmentValid, "Per-Hit returns exactly to neutral in rolling bass gap");
    }
}

void testManualAndStudioTransitions()
{
    constexpr int blockSize = 128, frames = 32768, change = 12800;
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(4, blockSize);
    std::size_t audioAllocations = 0, timerAllocations = 0;
    const auto setup = [&](KickLockAudioProcessor& processor, bool taper, float hz)
    {
        processor.applyFactoryPreset(5);
        setParameter(processor, "v2_latency_mode", 0);
        setParameter(processor, "v2_rotation_mode", taper ? 1.0f : 0.0f);
        setParameter(processor, "v2_sub_taper_freq", hz);
        setParameter(processor, "v2_manual_phase_deg", 75);
        processor.prepareToPlay(fs, blockSize);
    };
    const auto fill = [&](int n)
    {
        block.clear();
        for (int i = 0; i < blockSize; ++i)
            block.setSample(0, i, float(0.5 * std::sin(2 * pi * 165 * (n + i) / fs)));
    };
    const auto process = [&](KickLockAudioProcessor& processor)
    {
        AllocationGuard guard(audioAllocations);
        processor.processBlock(block, midi);
    };
    for (const auto* id : {"polarity_invert", "allpass_enable", "delay_ms", "v2_rotation_mode"})
    {
        KickLockAudioProcessor processor;
        setup(processor, false, 120);
        std::vector<float> output(frames);
        for (int n = 0; n < frames; n += blockSize)
        {
            if (n == change)
                setParameter(processor, id, std::string_view(id) == "delay_ms" ? -2.5f : 1.f);
            if (n == change + 4096)
                setParameter(processor, id, std::string_view(id) == "delay_ms" ? 2.5f : 0.f);
            fill(n);
            process(processor);
            std::copy_n(block.getReadPointer(0), blockSize, output.begin() + n);
        }
        output.erase(output.begin(), output.begin() + 8192);
        const auto hf = highBandDbfs(output);
        check(hf < -52, id);
        std::cout << "M3.5 transition " << id << " HF_dBFS=" << hf << '\n';
    }

    KickLockAudioProcessor changed, reference;
    setup(changed, true, 120);
    setup(reference, true, 330);
    changed.apvts.copyState();
    reference.apvts.copyState();
    std::vector<float> output;
    output.reserve(frames);
    double initialDifference = 0, lastDifference = 0, maxTimerMs = 0;
    auto& taperHz = *changed.apvts.getRawParameterValue("v2_sub_taper_freq");
    for (int n = 0; n < frames; n += blockSize)
    {
        if (n == change)
            taperHz.store(260, std::memory_order_relaxed);
        if (n == change + blockSize)
            taperHz.store(330, std::memory_order_relaxed);
        fill(n);
        process(changed);
        std::array<float, blockSize> candidate;
        std::copy_n(block.getReadPointer(0), blockSize, candidate.begin());
        if (n >= 8192)
            output.insert(output.end(), candidate.begin(), candidate.end());
        fill(n);
        process(reference);
        lastDifference = 0;
        for (int i = 0; i < blockSize; ++i)
            lastDifference = std::max(lastDifference, std::abs(double(candidate[i]) - block.getSample(0, i)));
        if (n == change - blockSize)
            initialDifference = lastDifference;
        if (n >= change)
        {
            // Advance wall time for the real message-thread timer and worker.
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            const auto start = std::chrono::steady_clock::now();
            {
                AllocationGuard guard(timerAllocations);
                juce::Timer::callPendingTimersSynchronously();
            }
            maxTimerMs = std::max(maxTimerMs, std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count());
        }
    }
    const auto taperHf = highBandDbfs(output);
    check(taperHf < -52 && initialDifference > 0.05 && lastDifference < 1e-5,
          "background Sub-Taper publishes the latest basis and crossfades without a click");
    check(audioAllocations == 0 && timerAllocations == 0,
          "manual and taper automation allocate neither in processBlock nor in the message timer");
    std::cout << "M3.5 taper HF_dBFS=" << taperHf << " initial_error=" << initialDifference
              << " settled_error=" << lastDifference << " max_timer_ms=" << maxTimerMs
              << " audio_allocations=" << audioAllocations << " timer_allocations=" << timerAllocations << '\n';
}

void testCleanV2Fixtures()
{
    constexpr int blockSize = 128;
    juce::AudioBuffer<float> block(4, blockSize);
    juce::MidiBuffer midi;
    for (const auto* name : {"repeatable_multi_note", "rapid_transitions"})
    {
        const auto fixture = generateAudioFixture(name, fs);
        KickLockAudioProcessor processor;
        processor.applyFactoryPreset(5); // Start with all post effects and legacy overrides off.
        setParameter(processor, "v2_latency_mode", 0);
        setParameter(processor, "v2_align_mode", 0);
        setParameter(processor, "v2_rotation_mode", 0);
        setParameter(processor, "v2_listen_mode", 1); // PDC-aligned kick + processed bass.
        processor.prepareToPlay(fs, blockSize);
        const int latency = processor.getLatencySamples();
        const auto frames = static_cast<int>(fixture.bass.size());
        AnalyticPhaseEstimator::LowPass wetLow, dryLow;
        wetLow.prepare(fs);
        dryLow.prepare(fs);
        double wetEnergy = 0, dryEnergy = 0;
        for (int offset = 0; offset < frames + latency; offset += blockSize)
        {
            block.clear();
            for (int i = 0; i < blockSize && offset + i < frames; ++i)
                for (int ch = 0; ch < 2; ++ch)
                {
                    block.setSample(ch, i, fixture.bass[offset + i]);
                    block.setSample(2 + ch, i, fixture.kick[offset + i]);
                }
            processor.processBlock(block, midi);
            for (int i = 0; i < blockSize; ++i)
            {
                const int t = offset + i - latency;
                if (t >= 0 && t < frames)
                {
                    const double wet = wetLow.process(block.getSample(0, i));
                    const double dry = dryLow.process(fixture.bass[t] + fixture.kick[t]);
                    wetEnergy += wet * wet;
                    dryEnergy += dry * dry;
                }
            }
        }
        ScopeFrame scope {};
        const bool haveScope = processor.readScopeFrame(scope);
        check(haveScope && std::any_of(scope.clashMap.begin(), scope.clashMap.end(), [](const auto& h) { return h.valid; })
              && std::isfinite(wetEnergy) && wetEnergy > 0 && dryEnergy > 0,
              "clean v2 fixture renders finite low band and makes Per-Hit decisions");
        std::cout << "M3.5 clean v2 " << name << " frames=" << frames << " PDC=" << latency
                  << " dry_sum_low_energy=" << dryEnergy << " v2_sum_low_energy=" << wetEnergy
                  << " delta_dB=" << 10 * std::log10(wetEnergy / dryEnergy) << '\n';
    }
}

void benchmarkStudio()
{
    constexpr int block = 128, frames = int(fs) * 10;
    std::array<float, block> left {}, right {}, outL {}, outR {};
    const float* in[] {left.data(), right.data()};
    float* out[] {outL.data(), outR.data()};
    for (int i = 0; i < block; ++i)
    {
        left[i] = float(0.5 * std::sin(2 * pi * i / block));
        right[i] = float(0.3 * std::cos(2 * pi * i / block));
    }
    for (const auto rotation : {PhaseAlignmentEngine::RotationMode::Full, PhaseAlignmentEngine::RotationMode::SubTaper})
    {
        PhaseAlignmentEngine engine;
        engine.prepare(fs, 2, PhaseAlignmentEngine::LatencyMode::Studio);
        PhaseAlignmentEngine::Settings settings;
        settings.align = PhaseAlignmentEngine::AlignMode::Static;
        settings.rotation = rotation;
        settings.manualPhaseOffsetDeg = 60;
        engine.setSettings(settings);
        for (int n = 0; n < 8192; n += block)
            engine.process(in, nullptr, nullptr, out, nullptr, block);
        const auto start = std::chrono::steady_clock::now();
        for (int n = 0; n < frames; n += block)
            engine.process(in, nullptr, nullptr, out, nullptr, block);
        const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::cout << "M3.5 CPU Studio/" << (rotation == PhaseAlignmentEngine::RotationMode::Full ? "Full" : "SubTaper")
                  << " audio_s=10 wall_s=" << seconds << " realtime_multiplier=" << 10 / seconds << '\n';
    }
}

void testPhase2Performance()
{
    KickLockAudioProcessor processor;
    const auto prepStart = std::chrono::steady_clock::now();
    processor.prepareToPlay(fs, 256);
    const auto prepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepStart).count();
    check(prepMs < 150.0, "Phase 2 prepareToPlay @ 48 kHz completes under 150 ms");

    constexpr int blockSize = 128, frames = 24576;
    juce::AudioBuffer<float> block(4, blockSize);
    juce::MidiBuffer midi;
    processor.applyFactoryPreset(5);
    setParameter(processor, "v2_latency_mode", 0);
    setParameter(processor, "v2_rotation_mode", 1);
    setParameter(processor, "allpass_enable", 1);
    processor.prepareToPlay(fs, blockSize);

    std::vector<float> output;
    output.reserve(frames);
    std::size_t allocations = 0;
    int nonFinite = 0;
    const auto sweepStart = std::chrono::steady_clock::now();
    for (int n = 0; n < frames; n += blockSize)
    {
        const float u = static_cast<float>(n) / static_cast<float>(frames);
        setParameter(processor, "v2_manual_phase_deg", -120.0f + 240.0f * u);
        setParameter(processor, "allpass_freq", 45.0f + 200.0f * u);
        block.clear();
        for (int i = 0; i < blockSize; ++i)
        {
            const float bass = static_cast<float>(0.4 * std::sin(2 * pi * 65 * (n + i) / fs));
            block.setSample(0, i, bass);
            block.setSample(1, i, bass);
        }
        {
            AllocationGuard guard(allocations);
            processor.processBlock(block, midi);
        }
        for (int i = 0; i < blockSize; ++i)
            nonFinite += !std::isfinite(block.getSample(0, i)) + !std::isfinite(block.getSample(1, i));
        if (n >= 8192)
            output.insert(output.end(), block.getReadPointer(0), block.getReadPointer(0) + blockSize);
    }
    const double wallSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - sweepStart).count();
    const double audioSeconds = static_cast<double>(frames) / fs;
    const double hf = highBandDbfs(output);
    check(allocations == 0 && nonFinite == 0 && hf < -52.0 && (audioSeconds / wallSeconds) > 2.0,
          "Phase 2 rapid Sub-Taper Manual Phase and allpass_freq sweep stays click-free, finite, RT-safe and fast");
    std::cout << "Phase2 prepare_ms=" << prepMs << " sweep_HF_dBFS=" << hf
              << " sweep_realtime=" << (audioSeconds / wallSeconds) << "x allocations=" << allocations << '\n';
    processor.releaseResources();
}

}

int main(int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI initialiseJuce;
    std::cout << std::fixed << std::setprecision(9);
    if (argc == 2 && std::string_view(argv[1]) == "--benchmark-studio")
    {
        benchmarkStudio();
        return EXIT_SUCCESS;
    }
    testConvolver();
    testFir();
    testIir();
    testSubTaper();
    testCrossfader();
    testRealtime();
    testPhaseConventionAndBasis();
    testEngineSweep();
    testOptimizeAndEdm();
    testEngineTimingAndRealtime();
    testSawHarmonicAndStereo();
    testPostChain();
    testLinkedPeakGuardRelease();
    testTripleBuffer();
    testProcessorIntegration();
    testStoppedPdcAndAutoDuckCompatibility();
    testChoiceAndManualCrossover();
    testLiveNeutralUsesOnePath();
    testDuckerRateChange();
    testSilentBassAfterRelease();
    testWideAndRapidPerHitDecay();
    testManualAndStudioTransitions();
    testCleanV2Fixtures();
    testPhase2Performance();
    benchmarkStudio();
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
