#pragma once

namespace kicklock::v2
{
class DualBranchCrossfader
{
public:
    enum class Mode { full, light, arc };
    void prepare(double sampleRate, int channels, double fadeMs = 12) noexcept;
    void reset(double radians = 0, Mode mode = Mode::full) noexcept;
    void setPhase(double radians, Mode mode = Mode::full) noexcept;
    void process(const float* const* inPhase, const float* const* quadrature,
                 float* const* output, int frames) noexcept;

private:
    struct Vector { double cosine = 1; double sine = 0; };
    static Vector vectorFor(double radians, Mode mode) noexcept;
    Vector currentVector() const noexcept;
    Vector from;
    Vector to;
    Vector initialSlope {0, 0};
    int normalLength = 1, arcLength = 1;
    bool arc = false;
    double startAngle = 0, turn = 0;
    int length = 1;
    int position = 1;
    int channels = 1;
};
}
