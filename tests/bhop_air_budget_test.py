"""Exercise the BHop mode's real cvar values and air-budget hook on both grids."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
mode = root / 'src/kz/mode'
source = (mode / 'kz_bhop.cpp').read_text()
cvars = (mode / 'kz_mode.h').read_text()
names = cvars[cvars.index('inline const char *modeCvarNames[]'):cvars.index('static_assert(KZ_ARRAYSIZE(modeCvarNames)')]


def extract_method(signature):
    start = source.index(signature)
    end = source.index('\n\t\t}', start) + len('\n\t\t}')
    return source[start:end].replace(' override', '') + '\n'


config = extract_method('const CVValue_t *GetModeConVarValues()')
hook = extract_method('void OnAirAccelerate(')

fixture = r'''
#include "kz/mode/bhop_rules.h"
#include <algorithm>
#include <cassert>
#include <iterator>
using namespace KZ::bhop;
using f32 = float;
using CVValue_t = float;
struct Vector { float x = 1.0f, y = 0.0f; };
struct MoveData { struct { float y = 0.0f; } m_vecViewAngles; };
struct Player {
    MoveData *currentMoveData;
    template<typename... Args> void PrintConsole(Args...) {}
};
#define DEG2RAD(value) ((value) * 0.017453292519943295f)
#define KZ_ARRAYSIZE std::size
'''

entry = r'''
constexpr auto MODECVAR_COUNT = KZ_ARRAYSIZE(modeCvarNames);
struct Mode {
    explicit Mode(int rate) : rate(rate), grid(rate) {}
    int rate;
    Grid grid;
    AirYawSamples airYaw;
    MoveData move;
    Player fixturePlayer {&move};
    Player *player = &fixturePlayer;
    int traceRemaining = 0;
    MovementSegment segment;
    std::int64_t lastAirWindow = -1;
    int skippedAirCalls = 0, airGaps = 0, airBudgets = 0;
    MovementSegment GetSegment() const { return segment; }
'''

scenarios = r'''
};

void CheckSplit(int rate, MovementSegment first, MovementSegment second, MovementSegment next) {
    Mode mode(rate);
    const auto setting = [&](std::string_view name) {
        const auto it = std::find(std::begin(modeCvarNames), std::end(modeCvarNames), name);
        assert(it != std::end(modeCvarNames));
        return mode.GetModeConVarValues()[it - std::begin(modeCvarNames)];
    };
    const float airAccelerate = setting("sv_airaccelerate");
    assert(airAccelerate == 1000.0f);
    assert(setting("sv_air_max_wishspeed") == 30.0f);

    Vector wishDir;
    float rawWishSpeed = 250.0f;
    const auto call = [&](MovementSegment segment) {
        mode.segment = segment;
        float acceleration = airAccelerate;
        mode.OnAirAccelerate(wishDir, rawWishSpeed, acceleration);
        assert(rawWishSpeed == 250.0f);
        return acceleration;
    };
    assert(std::abs(call(first) * first.dt - airAccelerate / rate) < 1e-4f);
    assert(call(second) == 0.0f);
    assert(call({}) == airAccelerate);
    assert(std::abs(call(next) * next.dt - airAccelerate / rate) < 1e-4f);
    assert(mode.airBudgets == 2 && mode.skippedAirCalls == 1 && mode.airGaps == 0);
}

void CheckSmoothTurn(int rate, float expectedWishY) {
    Mode mode(rate);
    mode.airYaw.Observe({99, 14, -6.0f, 0.0f, 1.0f, false});
    mode.airYaw.Observe({100, 15, -3.0f, 0.0f, 1.0f, false});
    mode.airYaw.Observe({101, 16, 0.0f, 0.0f, 1.0f, false});

    Vector wishDir;
    float wishSpeed = 250.0f;
    float acceleration = 1000.0f;
    mode.segment = {16, 0, .2f, .003125f, true};
    mode.OnAirAccelerate(wishDir, wishSpeed, acceleration);
    assert(std::abs(wishDir.y - expectedWishY) < 1e-5f);
    assert(std::abs(std::hypot(wishDir.x, wishDir.y) - 1.0f) < 1e-5f);
    assert(std::abs(acceleration * mode.segment.dt - 1000.0f / rate) < 1e-5f);

    wishDir = {};
    mode.segment = {16, .2f, .3f, .0015625f, true};
    mode.OnAirAccelerate(wishDir, wishSpeed, acceleration);
    assert(wishDir.y == 0.0f && acceleration == 0.0f);
}

void CheckCssGainAcrossWorldTicks() {
    Mode css(100);
    constexpr int firstTick = 16;
    constexpr float initialYaw = 177.0f;
    constexpr float degreesPerWorldTick = 3.0f;
    Vector actual {29.0f, 650.0f}, expected = actual;

    const auto direction = [](float yaw) {
        return Vector {std::cos(DEG2RAD(yaw)), std::sin(DEG2RAD(yaw))};
    };
    const auto sourceAirStep = [](Vector &velocity, Vector wish, float budget) {
        const float projection = velocity.x * wish.x + velocity.y * wish.y;
        const float impulse = std::clamp(30.0f - projection, 0.0f, budget);
        velocity.x += wish.x * impulse;
        velocity.y += wish.y * impulse;
    };

    // Reference usercmds sample a constant angular velocity every 10 ms.
    for (int step = 0; step < 25; ++step) {
        const float yaw = initialYaw + step * 0.01f * 64.0f * degreesPerWorldTick;
        sourceAirStep(expected, direction(yaw), 1000.0f * 250.0f / 100.0f);
    }

    assert(std::hypot(expected.x, expected.y) - std::hypot(actual.x, actual.y) > 15.0f);

    for (int tick = firstTick - 2; tick < firstTick + 16; ++tick) {
        const float yaw = std::remainder(initialYaw + (tick - firstTick + 1) * degreesPerWorldTick, 360.0f);
        css.airYaw.Observe({100 + tick, tick, yaw, 0.0f, 1.0f, false});
        if (tick < firstTick) {
            continue;
        }
        css.move.m_vecViewAngles.y = yaw;
        const auto base = tick * UnitsPerWorldTick;
        float start = 0.0f;
        for (auto next = css.grid.NextAfter(base); start < 1.0f; next += css.grid.step) {
            const float end = next < base + UnitsPerWorldTick ? (Grid::Deadline(next) - tick / 64.0f) * 64.0f : 1.0f;
            const float dt = (end - start) / 64.0f;
            css.segment = {tick, start, end, dt, true};
            Vector wish = direction(yaw);
            float wishSpeed = 250.0f;
            float acceleration = 1000.0f;
            css.OnAirAccelerate(wish, wishSpeed, acceleration);
            sourceAirStep(actual, wish, acceleration * wishSpeed * dt);
            start = end;
        }
    }

    assert(css.airBudgets == 25 && css.skippedAirCalls == 15 && css.airGaps == 0);
    assert(std::hypot(actual.x - expected.x, actual.y - expected.y) < 0.001f);
}

int main() {
    CheckCssGainAcrossWorldTicks();
    CheckSmoothTurn(100, -0.05233596f); // sin(-3 degrees) at the CSS window start
    CheckSmoothTurn(128, -0.02617695f); // sin(-1.50 degrees) at the 128 Hz window end
    // The 100 Hz step spans a mandatory 64 Hz world boundary.
    CheckSplit(100, {0, .64f, 1, .005625f, true}, {1, 0, .28f, .004375f, true}, {1, .28f, .92f, .01f, true});
    // An input transition divides the first 128 Hz step in two.
    CheckSplit(128, {0, 0, .25f, .00390625f, true}, {0, .25f, .5f, .00390625f, true}, {0, .5f, 1, .0078125f, true});
}
'''

with tempfile.TemporaryDirectory(prefix='bhop-air-budget-') as directory:
    cpp = Path(directory) / 'air.cpp'
    binary = cpp.with_suffix('')
    cpp.write_text(fixture + names + entry + config + hook + scenarios)
    subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(root / 'src'), str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
