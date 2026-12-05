#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <type_traits>

namespace kicklock::v2
{
template <typename T>
class TripleBuffer
{
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(std::atomic<std::uint8_t>::is_always_lock_free);
    static constexpr std::uint8_t dirty = 4;
public:
    // A slot belongs exclusively to its current owner. Only the middle slot
    // can change hands, and the reader copies before relinquishing its slot.
    void publish(const T& frame) noexcept
    {
        frames[back] = frame;
        back = middle.exchange(static_cast<std::uint8_t>(back | dirty), std::memory_order_acq_rel) & 3;
    }
    bool read(T& frame) noexcept
    {
        if ((middle.load(std::memory_order_acquire) & dirty) == 0)
            return false;
        front = middle.exchange(front, std::memory_order_acq_rel) & 3;
        frame = frames[front];
        return true;
    }
private:
    std::array<T, 3> frames {};
    std::atomic<std::uint8_t> middle {1};
    std::uint8_t front = 0, back = 2;
};
}
