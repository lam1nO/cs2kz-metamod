#include "kz/mode/bhop_rules.h"

#include <cassert>
#include <cmath>

using namespace KZ::bhop;

static void FirstHeldHopAfterLanding()
{
	const Grid css(100);
	const Grid go(128);
	LandingJumpGate gate;
	const auto step = [](std::int64_t tick, float start, float end) {
		return MovementSegment {tick, start, end, static_cast<float>((end - start) * WorldTickInterval), end > start};
	};

	// The mandatory 64 Hz cut sits inside a 100 Hz step. The preceding
	// air move already landed, so the next native check needs the held input.
	gate.RecordLanding(step(0, 0.64f, 1.0f), true);
	assert(gate.Check(css, step(1, 0.0f, 0.28f), true, true) == JumpCheck::FreshLanding);
	assert(gate.Check(css, step(1, 0.0f, 0.28f), true, true) == JumpCheck::Suppress); // same cut, already consumed

	// A non-grid input cut can land early even at 128 Hz.
	gate.RecordLanding(step(2, 0.0f, 0.25f), true);
	assert(gate.Check(go, step(2, 0.25f, 0.25f), true, true) == JumpCheck::Native); // zero-time probe
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, true) == JumpCheck::FreshLanding);
	assert(gate.Check(go, step(2, 0.5f, 0.75f), true, true) == JumpCheck::Native);

	// At a grid boundary the landing consumes the same single opportunity.
	gate.RecordLanding(step(2, 0.0f, 0.5f), true);
	assert(gate.Check(go, step(2, 0.5f, 0.75f), true, true) == JumpCheck::FreshLanding);
	assert(gate.Check(go, step(2, 0.75f, 1.0f), true, true) == JumpCheck::Suppress);

	gate.RecordLanding(step(2, 0.0f, 0.25f), true);
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, false) == JumpCheck::Suppress); // released at the cut
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, true) == JumpCheck::Suppress); // no stored jump

	gate.RecordLanding(step(2, 0.0f, 0.25f), true);
	assert(gate.Check(go, step(2, 0.25f, 0.5f), false, true) == JumpCheck::Suppress); // no longer grounded
	gate.RecordLanding(step(2, 0.0f, 0.25f), true);
	assert(gate.Check(go, step(2, 0.375f, 0.5f), true, true) == JumpCheck::Suppress); // a step already elapsed

	gate.RecordLanding(step(2, 0.0f, 0.25f), false);
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, true) == JumpCheck::Suppress); // new press after landing
	gate.RecordLanding(step(2, 0.25f, 0.25f), true);
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, true) == JumpCheck::Suppress); // no positive-time contact

	gate.RecordLanding(step(2, 0.0f, 0.25f), true);
	gate.Clear(); // teleport, respawn, or movement-type discontinuity
	assert(gate.Check(go, step(2, 0.25f, 0.5f), true, true) == JumpCheck::Suppress);
}

static void AirYawUsesObservedCommandEndpoints()
{
	const Grid css(100);
	const Grid go(128);
	AirYawSamples yaw;
	const auto observe = [&yaw](int command, std::int64_t tick, float angle, float side = 1.0f, bool transition = false) {
		yaw.Observe({command, tick, angle, 0.0f, side, transition});
	};
	const auto correction = [&yaw](const Grid &grid, std::int64_t tick, double fraction, float angle) {
		return yaw.Correction(grid, grid.Window(tick, fraction), tick, angle);
	};

	observe(91, 14, 178.0f);
	assert(correction(go, 14, .0, 178.0f) == 0.0f); // first command
	observe(92, 15, -179.0f);
	assert(correction(go, 15, .0, -179.0f) == 0.0f); // one delta cannot identify a continuous turn
	observe(93, 16, -176.0f);
	assert(std::abs(correction(go, 16, .0, -176.0f) + 1.5f) < 1e-5f);
	assert(correction(go, 16, .5, -176.0f) == 0.0f);
	assert(std::abs(correction(css, 16, .0, -176.0f) + 1.08f) < 1e-5f);
	assert(correction(css, 16, .64, -176.0f) == 0.0f); // window ends beyond the last observed yaw
	assert(correction(go, 16, .0, -178.0f) == 0.0f); // engine used a different yaw
	assert(correction(go, 17, .0, -176.0f) == 0.0f); // stale command

	observe(94, 17, -173.0f, -1.0f, true);
	assert(correction(go, 17, .0, -173.0f) == 0.0f); // strafe transition
	observe(95, 18, -170.0f, -1.0f);
	assert(correction(go, 18, .0, -170.0f) == 0.0f);
	observe(96, 19, -173.0f, -1.0f);
	assert(correction(go, 19, .0, -173.0f) == 0.0f); // reversal
	observe(97, 20, -162.0f, -1.0f);
	observe(98, 21, -130.0f, -1.0f);
	assert(correction(go, 21, .0, -130.0f) == 0.0f); // discrete flick after less rapid turning
	observe(99, 22, -98.0f, -1.0f);
	assert(std::abs(correction(go, 22, .0, -98.0f) + 16.0f) < 1e-5f);
	observe(100, 23, -51.0f, -1.0f);
	assert(correction(go, 23, .0, -51.0f) == 0.0f); // an absolute angular limit
	observe(102, 24, -48.0f, -1.0f);
	assert(correction(go, 24, .0, -48.0f) == 0.0f); // dropped command
	observe(103, 26, -45.0f, -1.0f);
	assert(correction(go, 26, .0, -45.0f) == 0.0f); // world tick gap

	yaw.Clear(); // teleport, pawn change or server view-angle change
	observe(104, 27, -42.0f, -1.0f);
	assert(correction(go, 27, .0, -42.0f) == 0.0f);
}

int main()
{
	FirstHeldHopAfterLanding();
	AirYawUsesObservedCommandEndpoints();
	assert(ParseTickrate("100") == 100);
	assert(ParseTickrate("128") == 128);
	assert(ParseTickrate("100.0") == 0);
	assert(TickrateForMode("BHOP100") == 100);
	assert(TickrateForMode("BHOP128") == 128);
	assert(TickrateForMode("KZT") == 0);

	for (int rate : {100, 128})
	{
		const Grid grid(rate);
		for (int block = 0; block < 1000; ++block)
		{
			int count = 0;
			for (int tick = block * 16; tick < (block + 1) * 16; ++tick)
			{
				const auto base = tick * UnitsPerWorldTick;
				for (auto mark = grid.NextAfter(base); mark <= base + UnitsPerWorldTick; mark += grid.step)
				{
					const auto fraction = (Grid::Deadline(mark) - tick / 64.0) * 64.0;
					assert(grid.IsBoundary(tick, fraction));
					assert(grid.Window(tick, fraction) == mark / grid.step);
					++count;
				}
			}
			assert(count == rate / 4);
		}
	}

	for (int seconds : {32, 64, 256, 4096, 14400})
	{
		for (int rate : {100, 128})
		{
			const Grid grid(rate);
			for (auto window = seconds * rate; window < (seconds + 1) * rate; ++window)
			{
				const double time = Grid::Deadline(window * grid.step);
				const auto tick = static_cast<std::int64_t>(std::floor(time * 64));
				const auto fraction = time * 64 - tick;
				assert(grid.IsBoundary(tick, fraction));
				assert(grid.Window(tick, fraction) == window);
				assert(grid.Window(tick, fraction - 0.001) == window - 1);
			}
		}
	}

	const Grid css(100);
	assert(css.IsBoundary(0, 0.64));
	assert(!css.IsBoundary(1, 0.0)); // the 10–20 ms step straddles this world tick
	assert(css.IsBoundary(1, 0.28));
	assert(css.Window(0, 0.64) == css.Window(1, 0.0));
	assert(css.Window(1, 0.28) == css.Window(0, 0.64) + 1);
	assert(css.BoundariesInside(0, 0.0, 1.0) == 1);
	assert(css.BoundariesInside(0, 0.0, 0.64) == 0);
	assert(css.BoundariesInside(0, 0.64001, 1.0) == 0);
	assert(std::abs(ElapsedSeconds(123.25, 188.5) - 65.25 / 64.0) < 1e-12);
}
