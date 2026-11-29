#include "kz/trigger/bhop_push_contacts.h"

#include <cassert>
#include <cmath>
#include <limits>

using namespace KZ::bhop;

struct TestVelocity
{
	float x, y, z;

	bool operator!=(const TestVelocity &other) const { return x != other.x || y != other.y || z != other.z; }
	TestVelocity operator+(const TestVelocity &other) const { return {x + other.x, y + other.y, z + other.z}; }
	TestVelocity operator-(const TestVelocity &other) const { return {x - other.x, y - other.y, z - other.z}; }
	bool IsValid() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};

int main()
{
	const TestVelocity landed {0.0f, 0.0f, 0.0f};
	const TestVelocity incomingPawn {4.0f, -5.0f, -163.484f};
	TestVelocity repaired {};
	assert(ReconcileNativePushVelocity(landed, landed, incomingPawn, {184.0f, -5.0f, -163.484f}, false, repaired));
	assert(repaired.x == 180.0f && repaired.y == 0.0f && repaired.z == 0.0f);
	assert(ReconcileNativePushVelocity(landed, landed, incomingPawn, {4.0f, -5.0f, -103.484f}, false, repaired));
	assert(repaired.x == 0.0f && repaired.y == 0.0f && std::abs(repaired.z - 60.0f) < 0.001f);
	assert(!ReconcileNativePushVelocity(landed, {180.0f, 0.0f, 0.0f}, incomingPawn, {184.0f, -5.0f, -163.484f}, false, repaired));
	assert(!ReconcileNativePushVelocity(landed, landed, incomingPawn, {184.0f, -5.0f, -163.484f}, true, repaired));
	assert(!ReconcileNativePushVelocity(landed, landed, incomingPawn, incomingPawn, false, repaired));
	assert(!ReconcileNativePushVelocity(landed, landed, incomingPawn, {std::numeric_limits<float>::infinity(), -5.0f, -163.484f}, false, repaired));

	PushContacts contacts;
	assert(contacts.BeginGap(22, 100));
	assert(!contacts.BeginGap(22, 100));
	assert(contacts.NativeStart(22, true)); // ordinary overlap still owns the first Start
	assert(contacts.NativeTouch(22, 100, true)); // no synthetic pulse consumes an engine Touch
	assert(contacts.NativeTouch(22, 100, true)); // engine may deliver both native callbacks
	assert(!contacts.BeginSynthetic(22, 101));
	assert(contacts.NativeEnd(22));
	assert(contacts.NativeStart(22, true)); // a fast actual re-entry remains native

	assert(contacts.BeginGap(23, 200));
	assert(!contacts.Find(23)->NeedsEnd(200, false)); // candidate has not sent a Start
	assert(contacts.BeginSynthetic(23, 201));
	assert(!contacts.BeginSynthetic(23, 201));
	assert(!contacts.NativeStart(23, false)); // no duplicate output if native sees a near contact
	assert(contacts.NativeTouch(23, 201, false) == false);
	assert(contacts.Find(23)->NeedsEnd(201, false));
	assert(!contacts.Find(23)->NeedsEnd(201, true));
	assert(!contacts.NativeStart(23, true)); // actual overlap adopts the existing Start
	assert(!contacts.NativeTouch(23, 201, true)); // same physical phase already issued its pulse
	assert(contacts.NativeTouch(23, 202, true)); // subsequent continuous overlap is still native
	assert(!contacts.Find(23)->NeedsEnd(202, false));
	assert(contacts.NativeEnd(23));

	assert(contacts.BeginGap(24, 208));
	assert(contacts.NativeTouch(24, 208, true)); // actual Touch may participate even without a Start callback
	assert(!contacts.BeginSynthetic(24, 209));
	assert(contacts.BeginGap(25, 208));
	contacts.CancelMissedPushes();
	assert(!contacts.BeginSynthetic(25, 209)); // map velocity / positional teleport wins
	assert(contacts.BeginGap(26, 208));
	assert(!contacts.BeginSynthetic(26, 210)); // expired gap cannot push after a later jump
	contacts.Erase(26); // one-shot removal clears ownership
	assert(!contacts.Find(26));
	assert(contacts.BeginGap(0x1001a, 210)); // same index, new serial
	contacts.Clear();
	assert(!contacts.Find(0x1001a));
}
