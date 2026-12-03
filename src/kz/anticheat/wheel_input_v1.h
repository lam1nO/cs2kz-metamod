#pragma once

#include <array>
#include <cstdint>

// Game-thread ABI. The callback borrows the steps for this call only.
// Match the copy in the cs2kz fork when updating this contract.
namespace cyb_wheel_input
{
struct Step
{
    std::uint32_t button;
    float fraction;
    std::uint32_t pressed;
};
static_assert(sizeof(Step) == 12);

using Callback = void (*)(int slot, std::uint32_t pawn, int command, int tick, const Step *, int length);
inline Callback callback = nullptr;
inline std::uint64_t enabledSlots = 0;

inline void Set(std::uint64_t slots, Callback consumer)
{
    enabledSlots = consumer ? slots : 0;
    callback = enabledSlots ? consumer : nullptr;
}

inline bool Enabled(int slot)
{
    return slot >= 0 && slot < 64 && (enabledSlots & (std::uint64_t{1} << slot)) != 0;
}

// A producer calls once for each command, including commands without relevant input.
// Oversized or incomplete commands leave a gap that resets the detector.
template <typename Command>
void Observe(int slot, std::uint32_t pawn, const Command &command)
{
    if (!Enabled(slot) || !command.has_base())
        return;

    const auto &base = command.base();
    if (!base.has_client_tick() || base.subtick_moves_size() > 64)
        return;

    std::array<Step, 64> steps;
    int count = 0;
    for (const auto &step : base.subtick_moves())
    {
        const auto button = static_cast<std::uint32_t>(step.button() & std::uint64_t{6});
        if (!button)
            continue;
        steps[count++] = {button, step.when(), step.pressed() ? 1u : 0u};
    }
    callback(slot, pawn, command.cmdNum, base.client_tick(), steps.data(), count);
}
}
