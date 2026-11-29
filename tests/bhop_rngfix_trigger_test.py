"""Exercise the production trigger sweep and its once-only landing grace."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
trigger = root / "src/kz/trigger"
source = (trigger / "kz_trigger.cpp").read_text()
header = (trigger / "kz_trigger.h").read_text()
start = source.index("KZTriggerService::SweptTouches KZTriggerService::TouchTriggersAlongPath")
sweep = source[start:source.index("\n}\n", start) + 2]
start = header.index("bool ShouldEndMissingSweep(")
grace = header[start:header.index("\n\t\t}", start) + 4]

setup = r'''
#include <array>
#include <cassert>
#include <utility>
#include <vector>

struct Vector {
    float x = 0, y = 0, z = 0;
    bool operator!=(const Vector &other) const { return x != other.x || y != other.y || z != other.z; }
};
using CEntityHandle = unsigned;
constexpr int KZ_COLLISION_GROUP_STANDARD = 0;
struct bbox_t { Vector mins, maxs; };
struct Ray_t { Ray_t(Vector, Vector) {} };
struct trace_t {};
struct Pawn {
    CEntityHandle id = 4;
    Vector velocity, carry;
    CEntityHandle GetRefEHandle() const { return id; }
    Vector m_vecAbsVelocity() const { return velocity; }
    Vector m_vecBaseVelocity() const { return carry; }
};
struct CBaseEntity { virtual ~CBaseEntity() = default; };
struct CBaseTrigger : CBaseEntity {
    bool blocked = false, movesPawn = false;
    CEntityHandle id;
    explicit CBaseTrigger(CEntityHandle handle) : id(handle) {}
    bool PassesTriggerFilters(const Pawn *) const { return !blocked; }
};
struct CTraceFilterHitAllTriggers { std::vector<CEntityHandle> hitTriggerHandles; };
struct INavPhysicsInterface {
    static void TraceShape(Ray_t, Vector, Vector, CTraceFilterHitAllTriggers *filter, trace_t *) {
        filter->hitTriggerHandles = {0, 1};
    }
};
struct Entities {
    std::array<CBaseTrigger, 2> triggers {CBaseTrigger(0), CBaseTrigger(1)};
    CBaseEntity *GetEntityInstance(CEntityHandle handle) { return &triggers[handle]; }
};
Entities *GameEntitySystem() {
    static Entities entities;
    return &entities;
}
#define FOR_EACH_VEC(collection, index) for (std::size_t index=0; index<collection.size(); ++index)
struct Player {
    Pawn pawn;
    Vector origin, velocity;
    double teleport = 0;
    bool IsAlive() const { return true; }
    int GetCollisionGroup() const { return KZ_COLLISION_GROUP_STANDARD; }
    Pawn *GetPlayerPawn() { return &pawn; }
    double GetLastTeleportTime() const { return teleport; }
    void GetOrigin(Vector *out) const { *out = origin; }
    void GetVelocity(Vector *out) const { *out = velocity; }
};
struct Tracker {
    bool deferSweptEnd = false;
''' + grace + r'''
};
struct KZTriggerService {
    struct SweptTouches { int started = 0; bool interrupted = false; };
    SweptTouches TouchTriggersAlongPath(const Vector &, const Vector &, const bbox_t &, bool, bool);
    Player *player;
    std::array<bool, 2> started {};
    std::array<Tracker, 2> trackers {};
    static bool IsValidTrigger(CBaseTrigger *) { return true; }
    Tracker *GetTriggerTracker(CBaseTrigger *trigger) {
        return started[trigger->id] ? &trackers[trigger->id] : nullptr;
    }
    void StartTouch(CBaseTrigger *trigger) {
        assert(!started[trigger->id]);
        started[trigger->id] = true;
        if (trigger->movesPawn) {
            player->origin.z = 8.0f;
            player->teleport += 1.0;
        }
    }
};
'''

cases = r'''
int main() {
    Player player;
    auto &entities = *GameEntitySystem();

    KZTriggerService triggers {&player};
    entities.triggers[1].blocked = true;
    assert(triggers.TouchTriggersAlongPath({}, {}, {}, true, true).started == 1);
    assert(!triggers.trackers[0].ShouldEndMissingSweep(false)); // VNL's immediate overlap check
    assert(triggers.TouchTriggersAlongPath({}, {}, {}, true, false).started == 0); // native landing sweep
    assert(triggers.trackers[0].ShouldEndMissingSweep(false)); // later normal cleanup

    KZTriggerService teleports {&player};
    entities.triggers[1].blocked = false;
    entities.triggers[0].movesPawn = true;
    const auto result = teleports.TouchTriggersAlongPath({}, {}, {}, true, true);
    assert(result.started == 1 && result.interrupted);
    assert(!teleports.started[1]); // no old-path contact after a teleport
    assert(teleports.trackers[0].ShouldEndMissingSweep(false));

    KZTriggerService ordinary {&player};
    entities.triggers[0].movesPawn = false;
    assert(!ordinary.TouchTriggersAlongPath({}, {}, {}, false, false).interrupted);
    assert(ordinary.started[0] && ordinary.started[1]);
    assert(ordinary.trackers[0].ShouldEndMissingSweep(false)); // other modes keep their behavior
}
'''

with tempfile.TemporaryDirectory(prefix="bhop-rngfix-trigger-") as directory:
    case = Path(directory) / "test.cpp"
    binary = case.with_suffix("")
    case.write_text(setup + sweep + cases)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(case), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
