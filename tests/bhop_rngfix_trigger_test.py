"""Exercise the production trigger sweep and its once-only landing grace."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
trigger = root / "src/kz/trigger"
source = (trigger / "kz_trigger.cpp").read_text()
header = (trigger / "kz_trigger.h").read_text()
history = source[source.index("bool KZTriggerService::WasRngContactEnded"):source.index("KZTriggerService::SweptTouches KZTriggerService::TouchTriggersAlongPath")]
start = source.index("KZTriggerService::SweptTouches KZTriggerService::TouchTriggersAlongPath")
sweep = source[start:source.index("\n}\n", start) + 2]
start = header.index("bool ShouldEndMissingSweep(")
grace = header[start:header.index("\n\t\t}", start) + 4]

setup = r'''
#include <algorithm>
#include <array>
#include <cassert>
#include <utility>
#include <vector>

struct Vector {
    float x = 0, y = 0, z = 0;
    bool operator!=(const Vector &other) const { return x != other.x || y != other.y || z != other.z; }
};
using CEntityHandle = unsigned;
struct TickGlobals { int tickcount = 10; };
struct Utils {
    TickGlobals globals;
    TickGlobals *GetServerGlobals() { return &globals; }
} utils;
Utils *g_pKZUtils = &utils;
struct ContactHandles {
    std::vector<CEntityHandle> handles;
    bool HasElement(CEntityHandle handle) const { return std::find(handles.begin(), handles.end(), handle) != handles.end(); }
    void AddToTail(CEntityHandle handle) { handles.push_back(handle); }
    void RemoveAll() { handles.clear(); }
};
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
    bool blocked = false, movesPawn = false, clips = true;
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
    bool WasRngContactEnded(CEntityHandle trigger, CEntityHandle pawn) const;
    void RememberRngContactEnd(CEntityHandle trigger, CEntityHandle pawn);
    ContactHandles rngEndedContacts {};
    CEntityHandle rngEndedPawn = 0;
    int rngEndedTick = 0;
    unsigned rngDiscontinuity = 0;
    static bool IsValidTrigger(CBaseTrigger *) { return true; }
    static bool ClipsRngTrigger(CBaseTrigger *trigger, const Vector &, const Vector &, const bbox_t &) { return trigger->clips; }
    Tracker *GetTriggerTracker(CBaseTrigger *trigger) {
        return started[trigger->id] ? &trackers[trigger->id] : nullptr;
    }
    void StartTouch(CBaseTrigger *trigger, bool = false) {
        assert(!started[trigger->id]);
        started[trigger->id] = true;
        if (trigger->movesPawn) {
            player->origin.z = 8.0f;
            player->teleport += 1.0;
            ++rngDiscontinuity;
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

    KZTriggerService landingGap {&player};
    assert(landingGap.TouchTriggersAlongPath({}, {}, {}, true, false).started == 1);
    assert(!landingGap.trackers[0].ShouldEndMissingSweep(false, true)); // ground snap still pending
    assert(!landingGap.trackers[0].ShouldEndMissingSweep(false, true)); // another point update in same contact
    assert(!landingGap.trackers[0].ShouldEndMissingSweep(true, false)); // native contact adopts
    assert(landingGap.trackers[0].ShouldEndMissingSweep(false, false)); // verified exit reopens real entry

    KZTriggerService teleports {&player};
    entities.triggers[1].blocked = false;
    entities.triggers[0].movesPawn = true;
    const auto result = teleports.TouchTriggersAlongPath({}, {}, {}, true, true);
    assert(result.started == 1 && result.interrupted);
    assert(!teleports.started[1]); // no old-path contact after a teleport
    assert(teleports.trackers[0].ShouldEndMissingSweep(false));

    KZTriggerService protectedPath {&player};
    entities.triggers[0].movesPawn = false;
    entities.triggers[0].clips = false;
    assert(protectedPath.TouchTriggersAlongPath({}, {}, {}, true, false).started == 1);
    assert(!protectedPath.started[0] && protectedPath.started[1]);

    KZTriggerService overlapThenSweep {&player};
    entities.triggers[0].clips = true;
    overlapThenSweep.StartTouch(&entities.triggers[0]); // ordinary overlap
    overlapThenSweep.started[0] = false;
    overlapThenSweep.RememberRngContactEnd(0, player.pawn.id);
    assert(!overlapThenSweep.WasRngContactEnded(0, player.pawn.id + 1));
    assert(!overlapThenSweep.WasRngContactEnded(0x10000, player.pawn.id)); // reused entity index
    assert(overlapThenSweep.TouchTriggersAlongPath({}, {}, {}, true, false).started == 1);
    assert(!overlapThenSweep.started[0]); // no synthetic restart in the same tick
    assert(!overlapThenSweep.TouchTriggersAlongPath({}, {}, {}, false, false).interrupted);
    assert(overlapThenSweep.started[0]); // normal touch still allows re-entry
    overlapThenSweep.started[0] = false;
    ++utils.globals.tickcount;
    assert(overlapThenSweep.TouchTriggersAlongPath({}, {}, {}, true, false).started == 1);
    assert(overlapThenSweep.started[0]); // protected contact is allowed in the next world tick

    KZTriggerService ordinary {&player};
    assert(!ordinary.TouchTriggersAlongPath({}, {}, {}, false, false).interrupted);
    assert(ordinary.started[0] && ordinary.started[1]);
    assert(ordinary.trackers[0].ShouldEndMissingSweep(false)); // other modes keep their behavior
}
'''

with tempfile.TemporaryDirectory(prefix="bhop-rngfix-trigger-") as directory:
    case = Path(directory) / "test.cpp"
    binary = case.with_suffix("")
    case.write_text(setup + history + sweep + cases)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(case), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
