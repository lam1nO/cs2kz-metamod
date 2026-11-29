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

	assert(!HasNativePushProjection(180.0f, 24.0f)); // ordinary movement along the push axis
	assert(!HasNativePushProjection(180.0f, -180.0f)); // unrelated opposite movement
	assert(HasNativePushProjection(180.0f, 179.9f)); // queued native push
	PushContacts contacts;
	assert(contacts.BeginGap(22, 100));
	assert(!contacts.BeginGap(22, 100)); // once, even across input and world splits
	assert(!contacts.NativeStart(22, false)); // promote without duplicate I/O
	assert(!contacts.NativeStart(22, false)); // repeated callbacks stay one logical entry
	assert(!contacts.NativeTouch(22, 100));
	assert(contacts.NativeTouch(22, 101, true)); // steady overlapping push stays native
	assert(contacts.NativeEnd(22));
	assert(contacts.NativeStart(22)); // physical re-entry is a new contact
	assert(!contacts.BeginGap(22, 102));

	assert(contacts.BeginGap(23, 200));
	assert(!contacts.Find(23)->NeedsEnd(200, false));
	assert(contacts.Find(23)->NeedsEnd(201, false));
	assert(!contacts.Find(23)->NeedsEnd(201, true));
	assert(contacts.NativeEnd(23));
	assert(contacts.BeginGap(23, 203));
	contacts.Erase(23); // one-shot removes itself
	assert(!contacts.Find(23));
	assert(contacts.BeginGap(0x10017, 203)); // same index, new serial
	assert(contacts.BeginGap(24, 208));
	assert(!contacts.Find(24)->ConsumeMissedPush(true, false)); // grounded or real overlap still pending
	assert(!contacts.Find(24)->ConsumeMissedPush(false, true)); // authoritative push already queued
	assert(!contacts.Find(24)->ConsumeMissedPush(false, false)); // determined native speed; no fallback
	assert(contacts.BeginGap(25, 208));
	assert(contacts.Find(25)->ConsumeMissedPush(false, false)); // airborne, exactly one
	assert(!contacts.Find(25)->ConsumeMissedPush(false, false));
	assert(contacts.BeginGap(26, 208));
	assert(!contacts.NativeStart(26, false)); // raw start while still above the brush
	assert(contacts.NativeTouch(26, 208, true)); // actual overlap supersedes the dry synthetic Touch
	assert(!contacts.Find(26)->ConsumeMissedPush(false, false)); // physical contact uses native
	contacts.Clear();
	assert(!contacts.Find(0x10017));
}
