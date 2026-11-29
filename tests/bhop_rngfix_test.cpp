#include "kz/mode/bhop_rngfix.h"

#include <cassert>
#include <cmath>

using namespace KZ::bhop;

struct Vec
{
	float x, y, z;
};

int main()
{
	const Vec uphill {-0.6f, 0.0f, 0.8f}, downhill {0.6f, 0.0f, 0.8f}, floor {0.0f, 0.0f, 1.0f};
	const Vec incoming {500.0f, 0.0f, -80.0f}, collision {50.0f, 20.0f, 10.0f}, base {25.0f, 0.0f, 0.0f};
	Vec out;
	assert(RngUphillRewind(incoming, collision, uphill, 0.01f, out));
	assert(out.x == 45.0f && std::abs(out.z - 10.9f) < 0.001f);
	assert(!RngUphillRewind(incoming, collision, downhill, 0.01f, out));
	assert(!RngUphillRewind(incoming, collision, floor, 0.01f, out));
	assert(!RngUphillRewind(incoming, collision, uphill, 0.0f, out));

	assert(RngEdgeEndpoint(collision, incoming, floor, 0.01f, 0.5f, out));
	assert(out.x == 52.5f && out.y == collision.y && out.z == collision.z);
	assert(!RngEdgeEndpoint(collision, incoming, floor, 0.01f, 1.1f, out));

	const Vec local {475.0f, 0.0f, -500.0f}, landed {475.0f, 0.0f, 0.0f};
	assert(RngDownhillVelocity(local, base, landed, base, downhill, false, false, out));
	assert(out.x > landed.x && out.z == landed.z);
	const Vec boosted = out;
	assert(!RngDownhillVelocity(local, base, boosted, base, downhill, false, false, out));
	assert(!RngDownhillVelocity(local, base, landed, base, downhill, true, false, out));
	assert(!RngDownhillVelocity(local, base, landed, {26.0f, 0.0f, 0.0f}, downhill, false, false, out));

	const Vec destination {100.0f, 200.0f, 300.0f}, afterImpact {12.0f, 3.0f, 0.0f};
	RngTeleportHistory history;
	assert(!history.Register(8));
	assert(history.Register(8));
	assert(history.Register(9));
	assert(!history.Register(11));

	RngTelehopCandidate<Vec> telehop;
	assert(!telehop.Begin(17, 2, incoming, base, 800.0f, 0.01f, false, false, false));
	assert(!telehop.Begin(17, 2, incoming, base, 800.0f, 0.01f, true, false, true));
	assert(telehop.Begin(17, 2, incoming, base, 800.0f, 0.01f, true, false, false));
	telehop.Observe(destination, afterImpact, base);
	assert(telehop.Restore(17, 2, destination, afterImpact, base, out));
	assert(out.x == 475.0f && out.z == -84.0f);
	assert(!telehop.Restore(17, 2, destination, afterImpact, base, out));
	assert(telehop.Begin(17, 2, incoming, base, 800.0f, 0.01f, true, false, false));
	telehop.Observe(destination, afterImpact, base);
	assert(!telehop.Restore(17, 2, destination, {13.0f, 3.0f, 0.0f}, base, out));
	assert(telehop.Begin(17, 2, incoming, base, 800.0f, 0.01f, false, true, false));
	telehop.Observe(destination, afterImpact, base);
	assert(!telehop.Restore(18, 2, destination, afterImpact, base, out));
}
