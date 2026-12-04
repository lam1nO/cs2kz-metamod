#include "../src/kz/anticheat/wheel_input_v1.h"

#include <cassert>
#include <vector>

namespace
{
struct InputStep
{
    std::uint64_t mask;
    float fraction;
    bool down;

    std::uint64_t button() const { return mask; }
    float when() const { return fraction; }
    bool pressed() const { return down; }
};

struct Base
{
    int tick = 506;
    std::vector<InputStep> steps;

    bool has_client_tick() const { return tick >= 0; }
    int client_tick() const { return tick; }
    int subtick_moves_size() const { return static_cast<int>(steps.size()); }
    const auto &subtick_moves() const { return steps; }
};

struct Command
{
    bool present = true;
    int cmdNum = 604;
    Base protobuf;

    bool has_base() const { return present; }
    const auto &base() const { return protobuf; }
};

int deliveries;
std::vector<cyb_wheel_input::Step> received;

void Capture(int slot, std::uint32_t pawn, int command, int tick, const cyb_wheel_input::Step *steps, int length)
{
    assert(slot == 63 && pawn == 0x19002au && command == 604 && tick == 506);
    ++deliveries;
    received.assign(steps, steps + length);
}
}

int main()
{
    using namespace cyb_wheel_input;
    Command command;
    command.protobuf.steps = {{1, .1f, true}, {2, .125f, true}, {2, .25f, false}, {4, .5f, true}};
    const auto start = command.protobuf.steps;
    Observe(63, 0x19002au, command);
    assert(deliveries == 0);

    Set(std::uint64_t{1} << 63, Capture);
    assert(!Enabled(-1) && !Enabled(62) && Enabled(63) && !Enabled(64));
    Observe(62, 0x19002au, command);
    assert(deliveries == 0);
    Observe(63, 0x19002au, command);
    assert(deliveries == 1 && received.size() == 3);
    assert(received[0].button == 2 && received[0].fraction == .125f && received[0].pressed == 1);
    assert(received[1].button == 2 && received[1].fraction == .25f && received[1].pressed == 0);
    assert(received[2].button == 4 && received[2].fraction == .5f && received[2].pressed == 1);
    assert(command.protobuf.steps.size() == start.size() && command.protobuf.steps[1].mask == start[1].mask);

    command.protobuf.steps.clear();
    Observe(63, 0x19002au, command);
    assert(deliveries == 2 && received.empty());

    command.protobuf.steps.resize(65);
    Observe(63, 0x19002au, command);
    command.protobuf.steps.clear();
    command.protobuf.tick = -1;
    Observe(63, 0x19002au, command);
    command.present = false;
    Observe(63, 0x19002au, command);
    assert(deliveries == 2);

    Set(~std::uint64_t{0}, nullptr);
    assert(!Enabled(63));
}
