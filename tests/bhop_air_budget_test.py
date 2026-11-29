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
struct Vector {};
#define KZ_ARRAYSIZE std::size
'''

entry = r'''
constexpr auto MODECVAR_COUNT = KZ_ARRAYSIZE(modeCvarNames);
struct Mode {
    explicit Mode(int rate) : rate(rate), grid(rate) {}
    int rate;
    Grid grid;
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

int main() {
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
