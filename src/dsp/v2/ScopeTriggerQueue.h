#pragma once
#include <array>
#include <cstdint>

namespace kicklock::v2
{
// At most five hits in the 96 ms lookahead at minimum 20 ms retrigger.
struct ScopeTriggerQueue
{
    std::array<std::uint64_t, 8> due {};
    std::uint64_t clock = 0;
    unsigned head = 0, count = 0;

    bool tick(bool detected, int delay) noexcept
    {
        if (detected && count < due.size())
        {
            due[(head + count) % due.size()] = clock + static_cast<unsigned>(delay);
            ++count;
        }
        const bool ready = count != 0 && due[head] == clock;
        ++clock;
        if (ready)
        {
            head = (head + 1) % due.size();
            --count;
        }
        return ready;
    }
};
}
