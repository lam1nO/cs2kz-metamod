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
vanilla = (mode / 'kz_mode_vnl.cpp').read_text()
vanilla_init_start = vanilla.index('void KZVanillaModeService::Init()')
vanilla_init = vanilla[vanilla_init_start:vanilla.index('\n}', vanilla_init_start) + 2] + '\n'
ground_hooks = ''.join(extract_method(signature) for signature in (
    'void Init()', 'void Cleanup()', 'void OnPlayerMove()', 'void OnFriction()', 'void OnFrictionPost()',
    'void UpdateGroundPrestrafe()', 'void OnWalkMove()', 'void OnWalkMovePost()', 'void OnAirMove()',
    'bool IsWalkingDry()', 'bool IsWalkingOnGround()',
))

fixture = r'''
#include "kz/mode/bhop_rules.h"
#include "kz/mode/bhop_prestrafe.h"
#include "kz/mode/bhop_ssj.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <iterator>
using namespace KZ::bhop;
using f32 = float;
struct CVValue_t {
    float m_fl32Value;
    CVValue_t(float value) : m_fl32Value(value) {}
    operator float() const { return m_fl32Value; }
};
struct StopSpeed {
    CVValue_t value {91.0f};
    bool valid = true;
    bool hasData = true;
    bool IsValidRef() const { return valid; }
    bool IsConVarDataAvailable() const { return hasData; }
    float Get() const {
        assert(valid && hasData);
        return value;
    }
    StopSpeed *GetConVarData() { return this; }
    CVValue_t *Value(int) { return &value; }
} bhopStopSpeed;
namespace utils {
    float lastSentStopSpeed = 0.0f;
    void SendConVarValue(int slot, const StopSpeed &ref, const CVValue_t *value) {
        assert(slot == 4 && ref.valid && ref.hasData);
        lastSentStopSpeed = *value;
    }
}
namespace interfaces {
    struct Engine {
        int slot3Commands = 0;
        void ClientCommand(int slot, std::string_view command) {
            assert(slot == 4 && command == "slot3");
            ++slot3Commands;
        }
    } engine;
    Engine *pEngine = &engine;
}
constexpr int MOVETYPE_WALK = 2;
constexpr unsigned FL_ONGROUND = 1;
struct Vector { float x = 1.0f, y = 0.0f, z = 0.0f; float Length2D() const { return std::hypot(x, y); } };
struct MoveData {
    struct { float y = 0.0f; } m_vecViewAngles;
    float m_flMaxSpeed = 250.0f, m_flForwardMove = 0.0f, m_flSideMove = 0.0f;
    Vector m_vecVelocity;
};
struct Pawn {
    float water = 0.0f;
    unsigned flags = FL_ONGROUND;
    float m_flWaterLevel() const { return water; }
    unsigned m_fFlags() const { return flags; }
};
struct MovementServices {
    std::array<float, 4> m_arrForceSubtickMoveWhen {};
    void SetForcedSubtickMove(std::size_t index, float when) { m_arrForceSubtickMoveWhen[index] = when; }
};
struct TriggerService {
    void FinishGapPushContacts(bool) {}
    void ApplyMissedLandingPush() {}
};
struct Player {
    TriggerService triggers;
    TriggerService *triggerService = &triggers;
    MoveData *currentMoveData = nullptr;
    Pawn pawn;
    MovementServices services;
    bool alive = true, fake = false, connected = true;
    int moveType = MOVETYPE_WALK;
    float landingTime = 0.0f;
    bool nopre = false;
    bool IsAlive() const { return alive; }
    bool IsFakeClient() const { return fake; }
    bool GetClient() const { return connected; }
    int GetPlayerSlot() const { return 4; }
    MovementServices *GetMoveServices() { return &services; }
    int GetMoveType() const { return moveType; }
    Pawn *GetPlayerPawn() { return &pawn; }
    template<typename... Args> void PrintConsole(Args...) {}
};
namespace KZ::style {
    bool HasNopre(const Player *player) { return player->nopre; }
}
struct TestGlobals { float curtime = 10.0f; };
struct TestUtils {
    TestGlobals globals;
    TestGlobals *GetGlobals() { return &globals; }
} testUtils;
auto *g_pKZUtils = &testUtils;
struct KZVanillaModeService {
    Player *player = nullptr;
    void Init();
    void OnAirMove() {}
    void OnPlayerMove() {
        auto &limit = player->currentMoveData->m_flMaxSpeed;
        limit = std::min(limit, 250.0f);
    }
};
#define DEG2RAD(value) ((value) * 0.017453292519943295f)
#define KZ_ARRAYSIZE std::size
'''

entry = r'''
constexpr auto MODECVAR_COUNT = KZ_ARRAYSIZE(modeCvarNames);
struct Mode : KZVanillaModeService {
    explicit Mode(int rate) : rate(rate), grid(rate), groundRules(GroundRulesForTickrate(rate)) {
        player = &fixturePlayer;
        fixturePlayer.currentMoveData = &move;
    }
    int rate;
    Grid grid;
    GroundRules groundRules;
    GroundPrestrafe groundPrestrafe;
    bool walkingForPrestrafe = false;
    CVValue_t *stopSpeedValue = nullptr;
    f32 savedStopSpeed = 0.0f;
    AirYawSamples airYaw;
    SsjSeries ssj;
    MoveData move;
    Player fixturePlayer;
    std::array<float, 4> slots {};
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

    mode.ssj.Takeoff(260.0f, false);
    mode.move.m_vecVelocity.x = 15.0f;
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
    mode.move.m_vecVelocity.x = 40.0f;
    assert(call(second) == 0.0f);
    assert(call({}) == airAccelerate);
    mode.move.m_vecVelocity.x = 15.0f;
    assert(std::abs(call(next) * next.dt - airAccelerate / rate) < 1e-4f);
    const auto jump = mode.ssj.Takeoff(370.0f, true);
    assert(jump.gain == 50.0f && jump.sync == 100.0f);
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

void CheckGroundConVars(int rate, float accelerate, float friction, bool weaponAcceleration) {
    Mode mode(rate);
    const auto setting = [&](std::string_view name) {
        const auto it = std::find(std::begin(modeCvarNames), std::end(modeCvarNames), name);
        assert(it != std::end(modeCvarNames));
        return mode.GetModeConVarValues()[it - std::begin(modeCvarNames)];
    };
    assert(setting("sv_accelerate") == accelerate);
    assert(setting("sv_friction") == friction);
    assert(setting("sv_maxspeed") == 260.0f);
    assert(setting("sv_accelerate_use_weapon_speed") == float(weaponAcceleration));
}

void CheckPrestrafeScope(int rate) {
    Mode mode(rate);
    mode.move.m_vecVelocity = {260.0f, 0.0f, 0.0f};
    mode.move.m_vecViewAngles.y = 15.5f;
    mode.move.m_flForwardMove = 1.0f;
    for (int tick = 0; tick < 40; ++tick) {
        mode.segment = {tick, 0.0, 1.0, 0.015625, true};
        mode.OnPlayerMove();
    }
    assert(mode.move.m_flMaxSpeed == 289.0f);
    mode.fixturePlayer.pawn.flags = 0;
    mode.OnAirMove(); // Takeoff inside a PlayerMove that began on the ground.
    assert(mode.move.m_flMaxSpeed == 260.0f);
    mode.move.m_flMaxSpeed = 180.0f;
    mode.OnAirMove(); // A lower native cap still applies.
    assert(mode.move.m_flMaxSpeed == 180.0f);
    mode.OnPlayerMove();
    assert(mode.move.m_flMaxSpeed == 260.0f);
    mode.fixturePlayer.pawn.flags = FL_ONGROUND;
    mode.OnWalkMove();
    mode.move.m_vecVelocity = {300.0f, 0.0f, 45.0f};
    mode.OnWalkMovePost();
    assert(mode.move.m_vecVelocity.x == 289.0f && mode.move.m_vecVelocity.z == 45.0f);
    mode.move.m_vecVelocity.x = 700.0f;
    mode.OnWalkMove();
    mode.OnWalkMovePost();
    assert(mode.move.m_vecVelocity.x == 700.0f);
    mode.fixturePlayer.nopre = true;
    mode.OnPlayerMove();
    assert(mode.move.m_flMaxSpeed == 260.0f && mode.groundPrestrafe.Gain() == 0.0f);
}

void CheckGroundScope(int rate, float stopSpeed) {
    Mode mode(rate);
    mode.move.m_flMaxSpeed = 220.0f;
    mode.OnPlayerMove();
    assert(mode.move.m_flMaxSpeed == 260.0f);
    mode.OnFriction();
    assert(bhopStopSpeed.value == stopSpeed);
    mode.OnFrictionPost();
    assert(bhopStopSpeed.value == 91.0f);

    const auto checkNativeCap = [&] {
        mode.move.m_flMaxSpeed = 220.0f;
        mode.OnPlayerMove();
        assert(mode.move.m_flMaxSpeed == 220.0f);
        mode.OnFriction();
        assert(bhopStopSpeed.value == 91.0f);
        mode.OnFrictionPost();
    };
    mode.fixturePlayer.pawn.water = 1.0f;
    checkNativeCap();
    mode.fixturePlayer.pawn.water = 0.0f;
    mode.fixturePlayer.moveType = 9; // ladder
    checkNativeCap();
    mode.fixturePlayer.moveType = MOVETYPE_WALK;
    mode.fixturePlayer.alive = false;
    checkNativeCap();
    mode.fixturePlayer.alive = true;
    mode.fixturePlayer.fake = true;
    checkNativeCap();

    mode.fixturePlayer.fake = false;
    mode.fixturePlayer.pawn.flags = 0;
    mode.OnFriction();
    assert(bhopStopSpeed.value == 91.0f);
    mode.OnFrictionPost();
    mode.move.m_flMaxSpeed = 0.0f;
    mode.OnPlayerMove();
    assert(mode.move.m_flMaxSpeed == 0.0f);
}

void CheckModeLifecycle() {
    Mode mode(100);
    mode.Init();
    assert(interfaces::engine.slot3Commands == 1);
    assert(utils::lastSentStopSpeed == 75.0f);
    mode.slots[0] = 0.5f;
    mode.fixturePlayer.services.m_arrForceSubtickMoveWhen[0] = 0.5f;
    mode.Cleanup();
    assert(utils::lastSentStopSpeed == 91.0f);
    assert(mode.fixturePlayer.services.m_arrForceSubtickMoveWhen[0] == 0.0f);

    bhopStopSpeed.hasData = false;
    mode.Init();
    assert(interfaces::engine.slot3Commands == 2);
    mode.Cleanup();
    bhopStopSpeed.hasData = true;
    bhopStopSpeed.valid = false;
    mode.Init();
    assert(interfaces::engine.slot3Commands == 3);
    mode.Cleanup();
    bhopStopSpeed.valid = true;
    assert(utils::lastSentStopSpeed == 91.0f);
}

int main() {
    CheckModeLifecycle();
    CheckPrestrafeScope(100);
    CheckPrestrafeScope(128);
    CheckGroundScope(100, 75.0f);
    CheckGroundScope(128, 80.0f);
    CheckGroundConVars(100, 5.0f, 4.0f, false);
    CheckGroundConVars(128, 5.5f, 5.2f, true);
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
    cpp.write_text(fixture + vanilla_init + names + entry + config + hook + ground_hooks + scenarios)
    subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(root / 'src'), str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
